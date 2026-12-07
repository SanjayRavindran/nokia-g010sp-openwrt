/* SPDX-License-Identifier: GPL-2.0-only */
/* FIFO cases shared by the kernel module and the x86 userspace test. */
#ifndef LTQ_OSAL_FIFO_SELFTEST_H
#define LTQ_OSAL_FIFO_SELFTEST_H

#include "ifx_fifo.h"

static int ltq_fifo_invariant(const IFX_VFIFO *fifo, const char **why)
{
	if (fifo->used > fifo->size) {
		*why = "used exceeds size";
		return -1;
	}
	if (fifo->head >= fifo->size || fifo->tail >= fifo->size) {
		*why = "head or tail out of range";
		return -1;
	}
	if (fifo->wrap_at == 0 || fifo->wrap_at > fifo->size) {
		*why = "wrap_at out of range";
		return -1;
	}
	if (fifo->count == 0 &&
	    (fifo->used || fifo->head || fifo->tail ||
	     fifo->wrap_at != fifo->size)) {
		*why = "empty fifo did not reset indexes";
		return -1;
	}
	return 0;
}

static int ltq_fifo_selftest(const char **why)
{
	u8 storage[128];
	u8 raw_unaligned[16];
	IFX_VFIFO fifo;
	u8 *payload;
	u32 len = 0;
	u32 count;
	unsigned int i;

	*why = "init rejects a short, odd, or unaligned buffer";
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)storage, 32) != IFX_ERROR)
		return -1;
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 32), 7) != IFX_ERROR)
		return -1;
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 32), 30) != IFX_ERROR)
		return -1;
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)(raw_unaligned + 1),
			      (unsigned long *)(raw_unaligned + 13),
			      8) != IFX_ERROR)
		return -1;

	*why = "init of a 32-byte buffer";
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 32), 32) != IFX_SUCCESS)
		return -1;
	if (ltq_fifo_invariant(&fifo, why))
		return -1;
	if (!IFX_Var_Fifo_isEmpty(&fifo) || IFX_Var_Fifo_getCount(&fifo) != 0)
		return -1;

	*why = "len 0 and a too-large element are refused";
	if (IFX_Var_Fifo_writeElement(&fifo, 0) != NULL)
		return -1;
	if (IFX_Var_Fifo_writeElement(&fifo, 29) != NULL)
		return -1;
	if (fifo.count != 0 || fifo.used != 0)
		return -1;

	*why = "payload is the bytes after the 4-byte length";
	payload = IFX_Var_Fifo_writeElement(&fifo, 4);
	if (!payload)
		return -1;
	payload[0] = 'A';
	payload[1] = 'B';
	payload[2] = 'C';
	payload[3] = 'D';
	if (IFX_Var_Fifo_getCount(&fifo) != 1 || fifo.used != 8)
		return -1;
	payload = IFX_Var_Fifo_peekElement(&fifo, &len);
	if (!payload || len != 4 || payload[0] != 'A' || payload[3] != 'D')
		return -1;
	if (IFX_Var_Fifo_getCount(&fifo) != 1)
		return -1;
	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 4 || payload[0] != 'A')
		return -1;
	if (ltq_fifo_invariant(&fifo, why) || !IFX_Var_Fifo_isEmpty(&fifo))
		return -1;

	*why = "odd lengths keep their size and 4-byte stride";
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 64), 64) != IFX_SUCCESS)
		return -1;
	for (i = 1; i <= 5; i++) {
		payload = IFX_Var_Fifo_writeElement(&fifo, i);
		if (!payload)
			return -1;
		memset(payload, (int)(0x40 + i), i);
	}
	if (fifo.count != 5)
		return -1;
	for (i = 1; i <= 5; i++) {
		payload = IFX_Var_Fifo_readElement(&fifo, &len);
		if (!payload || len != i || payload[0] != (u8)(0x40 + i) ||
		    payload[i - 1] != (u8)(0x40 + i))
			return -1;
	}
	if (ltq_fifo_invariant(&fifo, why))
		return -1;

	*why = "drained fifo still accepts one element that fills it";
	/* Leave head in the middle, then drain, then ask for 28 of 32. */
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 32), 32) != IFX_SUCCESS)
		return -1;
	for (i = 0; i < 3; i++) {
		payload = IFX_Var_Fifo_writeElement(&fifo, 4);
		if (!payload)
			return -1;
		memset(payload, 0x11, 4);
	}
	if (fifo.head == 0)
		return -1;
	for (i = 0; i < 3; i++) {
		if (!IFX_Var_Fifo_readElement(&fifo, &len) || len != 4)
			return -1;
	}
	if (ltq_fifo_invariant(&fifo, why))
		return -1;
	payload = IFX_Var_Fifo_writeElement(&fifo, 28);
	if (!payload)
		return -1;
	memset(payload, 0x5a, 28);
	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 28 || payload[0] != 0x5a || payload[27] != 0x5a)
		return -1;
	if (ltq_fifo_invariant(&fifo, why))
		return -1;

	*why = "wrap charges the skipped tail and preserves order";
	memset(storage, 0, sizeof(storage));
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 40), 40) != IFX_SUCCESS)
		return -1;
	for (i = 0; i < 2; i++) {
		payload = IFX_Var_Fifo_writeElement(&fifo, 12);
		if (!payload)
			return -1;
		memset(payload, (int)(0x20 + i), 12);
	}
	/* Two 16-byte strides occupy [0,32). The last 8 bytes cannot hold
	 * another one, and tail is still 0 so wrapping would overwrite. */
	if (fifo.head != 32 || fifo.used != 32 ||
	    IFX_Var_Fifo_writeElement(&fifo, 12) != NULL)
		return -1;
	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 12 || payload[0] != 0x20)
		return -1;
	/* Free prefix is now [0,16). The element wraps, charging 8 bytes. */
	payload = IFX_Var_Fifo_writeElement(&fifo, 12);
	if (!payload || fifo.wrap_at != 32 || fifo.head != 16 || fifo.used != 40)
		return -1;
	memset(payload, 0x77, 12);
	if (IFX_Var_Fifo_writeElement(&fifo, 12) != NULL)
		return -1;

	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 12 || payload[0] != 0x21)
		return -1;
	/* Consumer is on the hole; peek must see past it without modifying
	 * the FIFO (used/tail/wrap_at untouched); read crosses it. */
	count = IFX_Var_Fifo_getCount(&fifo);
	payload = IFX_Var_Fifo_peekElement(&fifo, &len);
	if (!payload || len != 12 || payload[0] != 0x77 ||
	    IFX_Var_Fifo_getCount(&fifo) != count || fifo.used != 24 ||
	    fifo.tail != 32 || fifo.wrap_at != 32)
		return -1;
	payload = IFX_Var_Fifo_peekElement(&fifo, &len);
	if (!payload || payload[0] != 0x77 || fifo.used != 24)
		return -1;
	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 12 || payload[11] != 0x77)
		return -1;
	if (ltq_fifo_invariant(&fifo, why) || fifo.used != 0)
		return -1;

	*why = "exact-fit element wraps head to 0 and reports full";
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 32), 32) != IFX_SUCCESS)
		return -1;
	payload = IFX_Var_Fifo_writeElement(&fifo, 28);
	if (!payload || fifo.head != 0 || fifo.used != 32 || fifo.count != 1)
		return -1;
	memset(payload, 0x3c, 28);
	if (IFX_Var_Fifo_writeElement(&fifo, 4) != NULL)
		return -1;
	payload = IFX_Var_Fifo_readElement(&fifo, &len);
	if (!payload || len != 28 || payload[0] != 0x3c || payload[27] != 0x3c)
		return -1;
	if (ltq_fifo_invariant(&fifo, why))
		return -1;

	*why = "8-byte element (fifo header, empty payload) round-trips";
	if (IFX_Var_Fifo_Init(&fifo, (unsigned long *)storage,
			      (unsigned long *)(storage + 128), 128) != IFX_SUCCESS)
		return -1;
	payload = IFX_Var_Fifo_writeElement(&fifo, 8);
	if (!payload)
		return -1;
	memset(payload, 0, 8);
	if (IFX_Var_Fifo_isEmpty(&fifo) || IFX_Var_Fifo_getCount(&fifo) != 1)
		return -1;
	if (!IFX_Var_Fifo_readElement(&fifo, &len) || len != 8)
		return -1;
	if (ltq_fifo_invariant(&fifo, why))
		return -1;

	*why = NULL;
	return 0;
}

#endif
