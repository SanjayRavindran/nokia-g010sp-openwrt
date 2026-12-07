/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SFP_PAGE_APPLY_H
#define SFP_PAGE_APPLY_H

#include "sff8472.h"

#include <stdint.h>

/* Same callback shape as sfp_dev_ioctl. The test passes a fake that
 * copies the driver's size_out, not the length the caller asked for. */
typedef int (*sfp_ioc_fn)(int fd, unsigned long cmd, void *arg, uint32_t len);

/* Factory A2[255] sequence (sfp_i2c_daemon FUN_00401d14 / FUN_00401ccc).
 * Returns 0, -2 if a dying-gasp ioctl failed, or -1 for the rest. */
int sfp_a2_page_apply(int onu_fd, const struct sff_page_plan *st,
		      sfp_ioc_fn ioc);

/* FIO_GTC_DYING_GASP_CFG_GET into struct gtc_dgasp_msg. w[0] and w[1]
 * are the first two host words of dying_gasp_msg (factory's layout). */
int sfp_dg_get_words(int fd, sfp_ioc_fn ioc, uint32_t w[2]);

#endif
