/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LTQ_OSAL_SELECT_H
#define LTQ_OSAL_SELECT_H

#include <linux/wait.h>

typedef wait_queue_head_t IFXOS_drvSelectQueue_t;

#define IFXOS_DRV_SEL_WAKEUP_TYPE_RD 1

static inline void IFXOS_DrvSelectQueueInit(IFXOS_drvSelectQueue_t *queue)
{
	init_waitqueue_head(queue);
}

static inline void IFXOS_DrvSelectQueueWakeUp(IFXOS_drvSelectQueue_t *queue,
					       unsigned int type)
{
	(void)type;
	wake_up_interruptible(queue);
}

#endif
