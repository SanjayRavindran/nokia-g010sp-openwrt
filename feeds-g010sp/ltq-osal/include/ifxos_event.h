/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Binary auto-reset event.
 *
 * Every GPL kernel caller passes NULL as the third argument and a non-zero
 * timeout (1000 or 10000). Nothing reads a remaining-time output. The pointer
 * is ignored; it is not written, because the only observed value is NULL.
 *
 * timeout_ms == 0 does not sleep: success only if the event is already
 * signaled (and that signal is consumed). No compiled kernel caller passes
 * 0. An infinite wait would be the unsafe reading: a missed wakeup would
 * block until process kill. Zero matches wait_event_timeout(0).
 *
 * Two wakeups before a successful wait coalesce. The GPL callers use the
 * event as a "look at the FIFO / run flag" poke, not as a counted semaphore.
 * A successful wait clears the signal so the next wait blocks again.
 *
 * If the current task is an IFXOS thread with shutdown requested, the wait
 * returns IFX_ERROR without consuming a real signal, so ThreadDelete's
 * timeout is not stuck behind a 10s measure wait.
 */
#ifndef LTQ_OSAL_EVENT_H
#define LTQ_OSAL_EVENT_H

#include <linux/atomic.h>
#include <linux/jiffies.h>
#include <linux/wait.h>
#include "ifxos_std_defs.h"
#include "ifxos_thread.h"

typedef struct {
	wait_queue_head_t queue;
	atomic_t signaled;
} IFXOS_event_t;

static inline int IFXOS_EventInit(IFXOS_event_t *event)
{
	if (!event)
		return IFX_ERROR;
	init_waitqueue_head(&event->queue);
	atomic_set(&event->signaled, 0);
	return IFX_SUCCESS;
}

static inline void ltq_osal_event_set_sleeper(IFXOS_ThreadCtrl_t *ctrl,
					      wait_queue_head_t *queue)
{
	unsigned long flags;

	if (!ctrl)
		return;
	spin_lock_irqsave(&ctrl->lock, flags);
	ctrl->sleep_queue = queue;
	spin_unlock_irqrestore(&ctrl->lock, flags);
}

static inline int IFXOS_EventWait(IFXOS_event_t *event, unsigned int timeout_ms,
				  void *unused)
{
	IFXOS_ThreadCtrl_t *ctrl;
	unsigned long timeout;
	long result;

	(void)unused;
	if (!event)
		return IFX_ERROR;
	ctrl = ltq_osal_current_thread();
	if (ctrl && atomic_read(&ctrl->stop))
		return IFX_ERROR;

	if (timeout_ms == 0) {
		if (atomic_cmpxchg(&event->signaled, 1, 0) == 1)
			return IFX_SUCCESS;
		return IFX_ERROR;
	}

	ltq_osal_event_set_sleeper(ctrl, &event->queue);
	if (ctrl && atomic_read(&ctrl->stop)) {
		ltq_osal_event_set_sleeper(ctrl, NULL);
		return IFX_ERROR;
	}

	timeout = max_t(unsigned long, 1UL, msecs_to_jiffies(timeout_ms));
	result = wait_event_interruptible_timeout(event->queue,
			atomic_read(&event->signaled) ||
			(ctrl && atomic_read(&ctrl->stop)),
			timeout);
	ltq_osal_event_set_sleeper(ctrl, NULL);

	if (ctrl && atomic_read(&ctrl->stop))
		return IFX_ERROR;
	if (result <= 0)
		return IFX_ERROR;
	/* F4/G4-3: consume atomically; a wake-up that lands after the
	 * wait condition is not lost, and a signal already consumed by
	 * another waiter is reported as a spurious return. */
	if (atomic_xchg(&event->signaled, 0) == 0)
		return IFX_ERROR;
	return IFX_SUCCESS;
}

static inline void IFXOS_EventWakeUp(IFXOS_event_t *event)
{
	if (!event)
		return;
	atomic_set(&event->signaled, 1);
	wake_up_interruptible(&event->queue);
}

static inline int IFXOS_EventDelete(IFXOS_event_t *event)
{
	/* No heap resource. Does not wake a waiter; the GPL shutdown path
	 * wakes first, then stops the thread, then deletes the event.
	 */
	(void)event;
	return IFX_SUCCESS;
}

#endif
