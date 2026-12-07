/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Replacement for the Lantiq BSP <falcon/sysctrl.h>, which kernel 6.12
 * does not ship. Clock bits use the same CLKEN/ACT/ACTS offsets and the
 * same write-1 strobe sequence as sysctl_activate() / sysctl_deactivate()
 * in arch/mips/lantiq/falcon/sysctrl.c.
 *
 * The clock block is the "sys1" reg of the gpon-optic node, stored in
 * optic_sys1_dt by probe. No private of_iomap: a missing node used to
 * skip the write and continue. Accessors are ltq_w32/ltq_r32 (__raw_*),
 * not readl/writel: Falcon is big-endian and a swapped mask would toggle
 * the wrong clock. The kernel already owns the mem region; probe does
 * not request it.
 */
#ifndef OPTIC_FALCON_SYSCTRL_H
#define OPTIC_FALCON_SYSCTRL_H

#include <linux/io.h>
#include <linux/types.h>
#include <lantiq.h>

/* Set by optic probe. NULL until the "sys1" reg is mapped. */
extern void __iomem *optic_sys1_dt;

/* Same offsets as falcon/sysctrl.c */
#define OPTIC_SYSCTL_CLKS	0x0000
#define OPTIC_SYSCTL_CLKEN	0x0004
#define OPTIC_SYSCTL_CLKCLR	0x0008
#define OPTIC_SYSCTL_ACTS	0x0020
#define OPTIC_SYSCTL_ACT	0x0024
#define OPTIC_SYSCTL_DEACT	0x0028

static inline void __iomem *optic_sys1_base(void)
{
	return optic_sys1_dt;
}

static inline u32 optic_sys1_r32(unsigned int reg)
{
	void __iomem *base = optic_sys1_base();

	if (!base)
		return 0;
	return ltq_r32(base + reg);
}

static inline void optic_sys1_w32(u32 val, unsigned int reg)
{
	void __iomem *base = optic_sys1_base();

	if (!base) {
		pr_err("optic: SYS1 reg not mapped; mask 0x%x not written\n",
		       val);
		return;
	}
	ltq_w32(val, base + reg);
}

static inline void optic_sys1_wait(u32 mask, u32 test)
{
	int err = 1000000;

	do {
	} while (--err && ((optic_sys1_r32(OPTIC_SYSCTL_ACTS) & mask) != test));
	if (!err)
		pr_err("optic: SYS1 de/activation failed %08x %08x %08x\n",
		       mask, test, optic_sys1_r32(OPTIC_SYSCTL_ACTS) & mask);
}

static inline void sys1_hw_activate(u32 mask)
{
	optic_sys1_w32(mask, OPTIC_SYSCTL_CLKEN);
	optic_sys1_w32(mask, OPTIC_SYSCTL_ACT);
	optic_sys1_wait(mask, mask);
}

static inline void sys1_hw_deactivate(u32 mask)
{
	optic_sys1_w32(mask, OPTIC_SYSCTL_CLKCLR);
	optic_sys1_w32(mask, OPTIC_SYSCTL_DEACT);
	optic_sys1_wait(mask, 0);
}

/*
 * The only optic call is sys_gpe_hw_activate(0). A zero mask writes no
 * clock bits. GPE frequency is already enabled by falcon_gpe_enable() in
 * ltq_soc_init(). SYS GPE's membase stays static inside falcon/sysctrl.c,
 * so a non-zero mask has no equivalent to apply.
 */
static inline void sys_gpe_hw_activate(u32 mask)
{
	if (mask == 0)
		return;
#if 0
	/* PORT-TODO: non-zero SYS GPE mask. sysctl_membase[SYSCTL_SYSGPE]
	 * is not exported. Do not poke an unmapped address. Leave the
	 * domain untouched (disabled relative to this request). */
	(void)mask;
#endif
	WARN_ONCE(1, "optic: sys_gpe_hw_activate(0x%x) not applied, no SYS GPE mapping\n",
		  mask);
}

#endif
