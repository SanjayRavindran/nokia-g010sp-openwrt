// SPDX-License-Identifier: GPL-2.0-only
#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/string.h>

#include "ifxos_std_defs.h"
#include "ifxos_mutex.h"
#include "ifxos_event.h"
#include "ifxos_thread.h"
#include "ifxos_select.h"
#include "ifxos_memory_alloc.h"
#include "ifxos_time.h"
#include "ifxos_print_io.h"
#include "ifxos_debug.h"
#include "ifxos_device_io.h"
#include "fifo_selftest.h"

static atomic_t stuck_release;
static int arg_seen;

static int osal_exit_thread(IFXOS_ThreadParams_t *params)
{
	arg_seen = params->nArg1 == 0x111ul && params->nArg2 == 0x222ul;
	return 0;
}

static int osal_stuck_thread(IFXOS_ThreadParams_t *params)
{
	(void)params;
	while (!atomic_read(&stuck_release))
		schedule_timeout_uninterruptible(1);
	return 0;
}

static int osal_event_thread(IFXOS_ThreadParams_t *params)
{
	IFXOS_event_t *event = (IFXOS_event_t *)params->nArg1;

	/* Returns when shutdown kicks the wait, or after a real wakeup. */
	return IFXOS_EventWait(event, 30000, NULL);
}

static int osal_fail(const char *what)
{
	pr_err("ltq-osal test: %s\n", what);
	return -EIO;
}

static int osal_exercise_other_symbols(void)
{
	IFXOS_mutex_t lock;
	IFXOS_drvSelectQueue_t queue;
	unsigned int stamp;
	unsigned int delta;
	char output[16];
	void *memory;
	int result = 0;

	result = IFXOS_MutexInit(&lock);
	result |= IFXOS_MutexGet(&lock);
	IFXOS_MutexRelease(&lock);
	result |= IFXOS_MutexDelete(&lock);
	IFXOS_DrvSelectQueueInit(&queue);
	IFXOS_DrvSelectQueueWakeUp(&queue, IFXOS_DRV_SEL_WAKEUP_TYPE_RD);
	memory = IFXOS_MemAlloc(32);
	if (!memory)
		return -ENOMEM;
	IFXOS_MemFree(memory);
	IFXOS_MSecSleep(1);
	stamp = IFXOS_ElapsedTimeMSecGet(0);
	delta = IFXOS_ElapsedTimeMSecGet(stamp);
	/* Monotonic delta across this call is well under a second. */
	if (delta > 1000)
		return osal_fail("elapsed time jumped");
	result |= IFXOS_SNPrintf(output, sizeof(output), "%u", stamp);
	if (result < 0)
		return osal_fail("snprintf");
	return (IFX_NULL == NULL) ? 0 : -EINVAL;
}

static int osal_test_threads(void)
{
	IFXOS_ThreadCtrl_t ctrl;
	IFXOS_ThreadCtrl_t blocked;
	IFXOS_event_t event;
	ktime_t started;
	s64 elapsed_ms;

	memset(&ctrl, 0, sizeof(ctrl));
	if (IFXOS_ThreadDelete(&ctrl, 0) != IFX_ERROR)
		return osal_fail("delete of a zeroed control block");

	arg_seen = 0;
	if (IFXOS_ThreadInit(&ctrl, "osal-exit", osal_exit_thread,
			     4096, 0, 0x111, 0x222) != IFX_SUCCESS)
		return osal_fail("init exit thread");
	if (IFXOS_ThreadShutdown(&ctrl, 1000) != IFX_SUCCESS)
		return osal_fail("shutdown exit thread");
	if (ctrl.magic != LTQ_OSAL_THREAD_MAGIC || !ctrl.task)
		return osal_fail("shutdown released the thread");
	if (!arg_seen)
		return osal_fail("thread params");
	/* Already exited: timeout 0 must reap and must not sleep. */
	started = ktime_get();
	if (IFXOS_ThreadDelete(&ctrl, 0) != IFX_SUCCESS)
		return osal_fail("delete after shutdown");
	if (ktime_to_ms(ktime_sub(ktime_get(), started)) > 200)
		return osal_fail("delete timeout 0 blocked");
	if (ctrl.magic != 0 || ctrl.task)
		return osal_fail("delete kept the task");
	if (IFXOS_ThreadDelete(&ctrl, 0) != IFX_ERROR)
		return osal_fail("second delete");

	atomic_set(&stuck_release, 0);
	memset(&blocked, 0, sizeof(blocked));
	if (IFXOS_ThreadInit(&blocked, "osal-stuck", osal_stuck_thread,
			     4096, 0, 0, 0) != IFX_SUCCESS)
		return osal_fail("init stuck thread");
	started = ktime_get();
	if (IFXOS_ThreadDelete(&blocked, 50) != IFX_ERROR)
		return osal_fail("stuck thread was reaped inside 50ms");
	elapsed_ms = ktime_to_ms(ktime_sub(ktime_get(), started));
	if (elapsed_ms > 500)
		return osal_fail("timeout 50ms waited too long");
	if (blocked.magic != LTQ_OSAL_THREAD_MAGIC || !blocked.task)
		return osal_fail("failed delete released the live thread");
	if (IFXOS_ThreadInit(&blocked, "osal-stuck", osal_stuck_thread,
			     4096, 0, 0, 0) != IFX_ERROR)
		return osal_fail("init overwrote a live thread");
	atomic_set(&stuck_release, 1);
	if (IFXOS_ThreadDelete(&blocked, 2000) != IFX_SUCCESS)
		return osal_fail("reap stuck thread after release");

	if (IFXOS_EventInit(&event) != IFX_SUCCESS)
		return osal_fail("event init");
	if (IFXOS_EventWait(&event, 0, NULL) != IFX_ERROR)
		return osal_fail("event wait 0 on a clear event");
	IFXOS_EventWakeUp(&event);
	if (IFXOS_EventWait(&event, 0, NULL) != IFX_SUCCESS)
		return osal_fail("event wait 0 did not consume the signal");
	if (IFXOS_EventWait(&event, 0, NULL) != IFX_ERROR)
		return osal_fail("event signal was not auto-reset");
	started = ktime_get();
	if (IFXOS_EventWait(&event, 20, NULL) != IFX_ERROR)
		return osal_fail("event wait timed out as success");
	if (ktime_to_ms(ktime_sub(ktime_get(), started)) > 500)
		return osal_fail("event wait 20ms ran too long");

	memset(&blocked, 0, sizeof(blocked));
	if (IFXOS_ThreadInit(&blocked, "osal-ev", osal_event_thread,
			     4096, 0, (unsigned long)&event, 0) != IFX_SUCCESS)
		return osal_fail("init event thread");
	started = ktime_get();
	if (IFXOS_ThreadDelete(&blocked, 1000) != IFX_SUCCESS)
		return osal_fail("delete did not wake EventWait");
	elapsed_ms = ktime_to_ms(ktime_sub(ktime_get(), started));
	if (elapsed_ms > 800)
		return osal_fail("EventWait was not kicked before the timeout");
	if (IFXOS_EventDelete(&event) != IFX_SUCCESS)
		return osal_fail("event delete");
	return 0;
}

static int __init osal_compile_test_init(void)
{
	const char *why = NULL;
	int ret;

	ret = ltq_fifo_selftest(&why);
	if (ret)
		return osal_fail(why ? why : "fifo");
	ret = osal_exercise_other_symbols();
	if (ret)
		return ret;
	ret = osal_test_threads();
	if (ret)
		return ret;
	pr_info("ltq-osal test: thread, event, and fifo checks passed\n");
	return 0;
}

static void __exit osal_compile_test_exit(void)
{
}

module_init(osal_compile_test_init);
module_exit(osal_compile_test_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ltq-osal thread, event, and FIFO checks (do not load on the stick)");
