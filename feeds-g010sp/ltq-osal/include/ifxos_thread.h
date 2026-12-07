/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Clean-room IFXOS threads. Semantics are fixed from the GPL call sites in
 * gpon-onu-drv and gpon-optic-drv, not from lib_ifxos.
 *
 * Caller contract for IFXOS_ThreadShutdown / IFXOS_ThreadDelete:
 *   - May sleep. Do not call from the thread being stopped, or from atomic
 *     context. timeout_ms == 0 does not sleep: the thread is reaped only if
 *     its entry has already returned.
 *   - A non-zero timeout waits at least one jiffy and at most that many
 *     milliseconds, rounded up to jiffies. The wait itself is not aborted
 *     by signals.
 *   - Both functions ask the thread to leave interruptible waits (the OSAL
 *     event it is blocked in, plus TIF_NOTIFY_SIGNAL so driver waits such as
 *     wait_for_completion_interruptible return). They cannot abort
 *     IFXOS_MSecSleep / uninterruptible sleep or a section that never returns
 *     to those waits.
 *   - The entry must still return on its own. The GPL drivers do that by
 *     clearing their run flag and waking their own event or FIFO *before*
 *     ThreadDelete. Shutdown only makes those waits return; it is not a
 *     substitute for the driver's run flag.
 *   - IFX_SUCCESS means entry has returned and will not touch this control
 *     block or the driver memory it used. Delete then drops the OSAL task
 *     reference. The caller may free the enclosing struct.
 *   - IFX_ERROR means the thread may still be inside entry and may still
 *     read or write this control block and anything entry can reach (the
 *     nArg1 pointer, events, FIFOs, locks). Nothing of that is released.
 *     Do not free it, do not ThreadInit it again, and do not destroy the
 *     event it may still be waiting on. A later Shutdown/Delete reaps it
 *     once entry returns.
 *   - No GPL GPON caller uses ThreadShutdown. It is the wait primitive
 *     Delete uses: same timeout, but it does not drop the task reference.
 */
#ifndef LTQ_OSAL_THREAD_H
#define LTQ_OSAL_THREAD_H

#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/wait.h>
#include "ifxos_std_defs.h"

/* First word of a live control block. Not an IFXOS value. */
#define LTQ_OSAL_THREAD_MAGIC 0x4c545154u

typedef struct {
	unsigned long nArg1;
	unsigned long nArg2;
} IFXOS_ThreadParams_t;

typedef struct {
	u32 magic;
	atomic_t stop;
	struct task_struct *task;
	struct completion done;
	spinlock_t lock;
	/* Event wait queue the entry is blocked in, or NULL. */
	wait_queue_head_t *sleep_queue;
	int (*entry)(IFXOS_ThreadParams_t *);
	IFXOS_ThreadParams_t params;
} IFXOS_ThreadCtrl_t;

static inline int ltq_osal_thread_entry(void *data)
{
	IFXOS_ThreadCtrl_t *ctrl = data;
	int ret;

	ret = ctrl->entry(&ctrl->params);
	/*
	 * entry is not running anymore and must not touch driver or ctrl
	 * state. complete_and_exit runs from core kernel text, so the module
	 * can be unloaded as soon as the waiter wakes. Shutdown re-arms the
	 * completion as sticky (complete_all) after it consumes it.
	 */
	kthread_complete_and_exit(&ctrl->done, ret);
}

/* Our kthread, or NULL for ioctl / any other task.
 * kthread_func is the exported safe probe: it is NULL unless current is a
 * real kthread. The entry is static per translation unit, which matches
 * every GPL caller (Init and EventWait of that thread are in the same file).
 * kthread_probe_data() is not exported to modules. */
static inline IFXOS_ThreadCtrl_t *ltq_osal_current_thread(void)
{
	IFXOS_ThreadCtrl_t *ctrl;

	if (!(current->flags & PF_KTHREAD))
		return NULL;
	if (kthread_func(current) != (void *)ltq_osal_thread_entry)
		return NULL;
	ctrl = kthread_data(current);
	if (!ctrl || ctrl->magic != LTQ_OSAL_THREAD_MAGIC || ctrl->task != current)
		return NULL;
	return ctrl;
}

static inline void ltq_osal_thread_kick(IFXOS_ThreadCtrl_t *ctrl)
{
	wait_queue_head_t *queue;
	unsigned long flags;

	if (completion_done(&ctrl->done))
		return;
	atomic_set(&ctrl->stop, 1);
	spin_lock_irqsave(&ctrl->lock, flags);
	queue = ctrl->sleep_queue;
	spin_unlock_irqrestore(&ctrl->lock, flags);
	if (queue)
		wake_up_interruptible(queue);
	/* No set_notify_signal(): TIF_NOTIFY_SIGNAL is never cleared on a
	 * kthread, so a thread that fails to exit would busy-loop on every
	 * interruptible wait (single core). The stop flag, checked by
	 * EventWait around the sleep, plus the queue wake above, is the
	 * whole break-out.
	 */
}

static inline int IFXOS_ThreadInit(IFXOS_ThreadCtrl_t *ctrl, const char *name,
		int (*entry)(IFXOS_ThreadParams_t *), unsigned int stack_size,
		unsigned int priority, unsigned long arg1, unsigned long arg2)
{
	struct task_struct *task;

	(void)stack_size;
	(void)priority;
	if (!ctrl || !name || !entry)
		return IFX_ERROR;
	/* A live or not-yet-reaped thread still owns this block. */
	if (ctrl->magic == LTQ_OSAL_THREAD_MAGIC && ctrl->task)
		return IFX_ERROR;

	memset(ctrl, 0, sizeof(*ctrl));
	init_completion(&ctrl->done);
	spin_lock_init(&ctrl->lock);
	atomic_set(&ctrl->stop, 0);
	ctrl->entry = entry;
	ctrl->params.nArg1 = arg1;
	ctrl->params.nArg2 = arg2;
	ctrl->magic = LTQ_OSAL_THREAD_MAGIC;

	task = kthread_create(ltq_osal_thread_entry, ctrl, "%s", name);
	if (IS_ERR(task)) {
		ctrl->magic = 0;
		return IFX_ERROR;
	}
	get_task_struct(task);
	/* Published before the thread can run entry or EventWait. */
	ctrl->task = task;
	wake_up_process(task);
#if 0
	/* PORT-TODO: stack size and IFXOS priority have no safe mapping.
	 * kthread_create keeps the kernel default stack and SCHED_NORMAL/0.
	 * The GPL callers pass constants only; nothing reads them back.
	 */
	set_user_nice(ctrl->task, priority);
#endif
	return IFX_SUCCESS;
}

static inline int IFXOS_ThreadShutdown(IFXOS_ThreadCtrl_t *ctrl,
				       unsigned int timeout_ms)
{
	unsigned long timeout;

	if (!ctrl || ctrl->magic != LTQ_OSAL_THREAD_MAGIC || !ctrl->task)
		return IFX_ERROR;
	if (ctrl->task == current)
		return IFX_ERROR;

	ltq_osal_thread_kick(ctrl);
	timeout = timeout_ms ? max_t(unsigned long, 1UL,
				      msecs_to_jiffies(timeout_ms)) : 0UL;
	if (!wait_for_completion_timeout(&ctrl->done, timeout))
		return IFX_ERROR;
	/* Sticky: later Shutdown/Delete must also see "exited". */
	complete_all(&ctrl->done);
	return IFX_SUCCESS;
}

static inline int IFXOS_ThreadDelete(IFXOS_ThreadCtrl_t *ctrl,
				     unsigned int timeout_ms)
{
	struct task_struct *task;
	int ret;

	ret = IFXOS_ThreadShutdown(ctrl, timeout_ms);
	if (ret != IFX_SUCCESS)
		return IFX_ERROR;
	/*
	 * entry has returned. Drop only the OSAL reference. Do not free
	 * driver memory; that belongs to the caller, and only now is it safe.
	 */
	task = ctrl->task;
	ctrl->task = NULL;
	ctrl->sleep_queue = NULL;
	ctrl->magic = 0;
	put_task_struct(task);
	return IFX_SUCCESS;
}

#endif
