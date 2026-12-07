/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LTQ_OSAL_MUTEX_H
#define LTQ_OSAL_MUTEX_H

#include <linux/mutex.h>
#include "ifxos_std_defs.h"

typedef struct mutex IFXOS_mutex_t;

static inline int IFXOS_MutexInit(IFXOS_mutex_t *lock)
{
	mutex_init(lock);
	return IFX_SUCCESS;
}

static inline int IFXOS_MutexGet(IFXOS_mutex_t *lock)
{
	/* Not interruptible: callers skip the critical section on error, and a
	 * signal on an ioctl caller must not silently drop hardware setup. */
	mutex_lock(lock);
	return IFX_SUCCESS;
}

static inline void IFXOS_MutexRelease(IFXOS_mutex_t *lock)
{
	mutex_unlock(lock);
}

static inline int IFXOS_MutexDelete(IFXOS_mutex_t *lock)
{
	mutex_destroy(lock);
	return IFX_SUCCESS;
}

#endif
