/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Clean-room variable FIFO. Layout and operations are fixed from the GPL
 * ONU/optic call sites only (Init, writeElement, peekElement, readElement,
 * isEmpty, getCount).
 *
 * Element: native-endian u32 length, then `len` payload bytes, stride
 * ALIGN(len+4, 4). The pointer and *len handed back are the payload, which
 * is what the ioctls copy to userspace. len == 0 is rejected; every GPL
 * write passes at least the 8-byte fifo header.
 *
 * `count` is the element count (getCount / isEmpty). `used` is bytes occupied
 * including the padding skipped when an element does not fit before the end.
 * That padding is charged at wrap and released when the consumer reaches
 * wrap_at. Only readElement crosses that padding; peek never modifies the
 * FIFO (it can run outside the lock without corrupting used/tail).
 *
 * head == tail is ambiguous (empty or full), so free space comes from `used`,
 * never from the indexes alone. When count drops to 0 the indexes are reset.
 * Otherwise an empty FIFO whose head sits in the middle cannot place one
 * element that fits in the buffer but not in either fragment. The GPL buffers
 * are 512 or 4096 and 4-aligned; unaligned start/size is rejected because a
 * plain u32 access would fault on MIPS.
 *
 * The caller serializes every operation (the drivers take their own spinlock).
 * This header does not add a lock. peek is read-only, so a worker peeking
 * outside that lock can no longer corrupt used/tail (it may still see a
 * stale emptiness, which the callers re-check under the lock).
 */
#ifndef ONU_IFX_FIFO_H
#define ONU_IFX_FIFO_H

#include <linux/types.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include "ifxos_std_defs.h"

typedef struct {
	u8 *buf;
	u32 size, head, tail, used, count, wrap_at;
} IFX_VFIFO;

static inline void ltq_fifo_make_empty(IFX_VFIFO *fifo)
{
	fifo->head = 0;
	fifo->tail = 0;
	fifo->used = 0;
	fifo->count = 0;
	fifo->wrap_at = fifo->size;
}

static inline u32 ltq_fifo_stride(u32 len)
{
	return ALIGN(len + sizeof(u32), sizeof(u32));
}

static inline int IFX_Var_Fifo_Init(IFX_VFIFO *fifo, unsigned long *start,
				   unsigned long *end, unsigned int size)
{
	uintptr_t bytes;

	if (!fifo || !start || !end || end <= start)
		return IFX_ERROR;
	bytes = (uintptr_t)((u8 *)end - (u8 *)start);
	if (bytes < size || size < 8 || (size & 3) ||
	    ((uintptr_t)start & 3))
		return IFX_ERROR;
	fifo->buf = (u8 *)start;
	fifo->size = size;
	ltq_fifo_make_empty(fifo);
	return IFX_SUCCESS;
}

static inline void *IFX_Var_Fifo_writeElement(IFX_VFIFO *fifo, u32 len)
{
	u32 need, at;

	if (!fifo || !fifo->buf || !len || fifo->size < sizeof(u32) ||
	    len > fifo->size - sizeof(u32))
		return NULL;
	need = ltq_fifo_stride(len);
	if (need < len || need > fifo->size)
		return NULL;
	if (fifo->count == 0)
		ltq_fifo_make_empty(fifo);
	if (fifo->used > fifo->size || need > fifo->size - fifo->used)
		return NULL;
	if (fifo->head >= fifo->size || fifo->tail >= fifo->size)
		return NULL;

	at = fifo->head;
	if (at >= fifo->tail) {
		if (need > fifo->size - at) {
			if ((u64)need > fifo->tail ||
			    (u64)need + (fifo->size - at) >
			    (u64)fifo->size - fifo->used)
				return NULL;
			fifo->wrap_at = at;
			fifo->used += fifo->size - at;
			at = 0;
		}
	} else if (need > fifo->tail - at) {
		return NULL;
	}

	memcpy(fifo->buf + at, &len, sizeof(len));
	fifo->head = at + need;
	if (fifo->head == fifo->size)
		fifo->head = 0;
	fifo->used += need;
	fifo->count++;
	return fifo->buf + at + sizeof(u32);
}

/* Pure lookup: never writes to the FIFO. *skip is the padding hole the
 * consumer has to cross first (0 if none); only readElement applies it. */
static inline void *ltq_fifo_lookup(IFX_VFIFO *fifo, u32 *len, u32 *skip)
{
	u32 stored, at = 0;

	*skip = 0;
	if (!fifo || !len || !fifo->buf || !fifo->count)
		return NULL;
	if (fifo->tail >= fifo->size || fifo->head >= fifo->size)
		return NULL;
	/* wrap_at == size means "no hole". A hole starts at a head that
	 * could not hold the next element, which is never 0: an element
	 * larger than the whole buffer is already rejected. */
	if (fifo->wrap_at != fifo->size && fifo->tail == fifo->wrap_at) {
		u32 pad = fifo->size - fifo->tail;

		if (fifo->wrap_at > fifo->size || fifo->used < pad)
			return NULL;
		*skip = pad;
		at = 0;
	} else {
		at = fifo->tail;
	}
	if (at > fifo->size - sizeof(u32))
		return NULL;
	memcpy(&stored, fifo->buf + at, sizeof(stored));
	if (!stored || ltq_fifo_stride(stored) > fifo->size - at)
		return NULL;
	*len = stored;
	return fifo->buf + at + sizeof(u32);
}

/* Read-only: safe to call without the producers' lock as far as the FIFO
 * indexes go (the payload itself is still only stable under the caller's
 * own serialization of readElement). */
static inline void *IFX_Var_Fifo_peekElement(IFX_VFIFO *fifo, u32 *len)
{
	u32 skip;

	return ltq_fifo_lookup(fifo, len, &skip);
}

static inline void *IFX_Var_Fifo_readElement(IFX_VFIFO *fifo, u32 *len)
{
	u32 stride, skip;
	void *ptr = ltq_fifo_lookup(fifo, len, &skip);

	if (!ptr)
		return NULL;
	if (skip) {
		fifo->used -= skip;
		fifo->tail = 0;
		fifo->wrap_at = fifo->size;
	}
	stride = ltq_fifo_stride(*len);
	fifo->tail += stride;
	if (fifo->tail == fifo->size)
		fifo->tail = 0;
	fifo->used -= stride;
	fifo->count--;
	if (fifo->count == 0)
		ltq_fifo_make_empty(fifo);
	return ptr;
}

static inline int IFX_Var_Fifo_isEmpty(IFX_VFIFO *fifo)
{
	return !fifo || fifo->count == 0;
}

static inline u32 IFX_Var_Fifo_getCount(IFX_VFIFO *fifo)
{
	return fifo ? fifo->count : 0;
}

#endif
