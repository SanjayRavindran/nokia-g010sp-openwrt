/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LTQ_OSAL_MEMORY_ALLOC_H
#define LTQ_OSAL_MEMORY_ALLOC_H

#include <linux/slab.h>
#include <linux/vmalloc.h>

static inline void *IFXOS_MemAlloc(size_t size)
{
	return kvmalloc(size, GFP_KERNEL);
}

static inline void IFXOS_MemFree(const void *ptr)
{
	kvfree(ptr);
}

#endif
