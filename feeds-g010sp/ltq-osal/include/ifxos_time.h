/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The only GPL call is IFXOS_ElapsedTimeMSecGet(0) in drv_onu_ploam.c.
 * The uint32_t result is stored at a PLOAM state change and later reported
 * as elapsed_msec. It is not subtracted from another OSAL stamp in-tree.
 *
 * Contract chosen (the original clock source is not in the GPL drivers):
 *   monotonic milliseconds, truncated to 32 bits (wraps about every 49.7
 *   days). Not wall time, so it cannot step backwards. Not boottime, so a
 *   suspend gap is not counted; the sibling ONU second-clock is jiffies.
 *   Return value is (now - ref_msec) mod 2^32. ref 0 is therefore the stamp
 *   the PLOAM caller stores. A non-zero ref, which no current caller passes,
 *   is a previous stamp and yields a wrapped delta.
 */
#ifndef LTQ_OSAL_TIME_H
#define LTQ_OSAL_TIME_H

#include <linux/delay.h>
#include <linux/ktime.h>

static inline void IFXOS_MSecSleep(unsigned int milliseconds)
{
	/* Uninterruptible on purpose. Callers use this for fixed polls
	 * (MDIO settle, supervision). Thread shutdown does not cut it short.
	 */
	msleep(milliseconds);
}

static inline unsigned int IFXOS_ElapsedTimeMSecGet(unsigned int ref_msec)
{
	unsigned int now = (unsigned int)ktime_to_ms(ktime_get());

	return now - ref_msec;
}

#endif
