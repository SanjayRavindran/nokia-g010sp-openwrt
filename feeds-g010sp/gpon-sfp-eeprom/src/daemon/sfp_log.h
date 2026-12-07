/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SFP_LOG_H
#define SFP_LOG_H

#include <syslog.h>

void sfp_log_open(void);
void sfp_log_close(void);
void sfp_log(int priority, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

#endif
