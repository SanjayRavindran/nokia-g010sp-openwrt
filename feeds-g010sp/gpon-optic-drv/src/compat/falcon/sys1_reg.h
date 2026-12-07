/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * The BSP header <falcon/sys1_reg.h> is gone in kernel 6.12. The clock-bit
 * value used by this driver is the same one already published in
 * drv_optic_reg_sys1.h (CLKS_DCDCAPD_EN). Define it here only when that
 * header has not been included yet.
 */
#ifndef OPTIC_FALCON_SYS1_REG_H
#define OPTIC_FALCON_SYS1_REG_H

#ifndef CLKS_DCDCAPD_EN
#define CLKS_DCDCAPD_EN 0x00000400
#endif

#endif
