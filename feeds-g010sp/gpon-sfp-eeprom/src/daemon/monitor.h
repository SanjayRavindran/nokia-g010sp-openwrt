/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SFP_MONITOR_H
#define SFP_MONITOR_H

#include "sfp_cfg.h"

/* Load the image, program WP, then (unless proc_on is 0) set processing
 * enable. monitor != 0 stays in the DDM loop. confdir NULL is /etc/config. */
int sfp_service(struct sfp_cfg *cfg, const char *confdir, int do_monitor,
		int proc_on);

#endif
