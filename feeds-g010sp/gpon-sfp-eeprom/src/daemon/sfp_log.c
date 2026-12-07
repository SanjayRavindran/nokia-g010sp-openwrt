/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "sfp_log.h"

#include <stdarg.h>
#include <stdio.h>

#ifdef HAVE_UBOX
#include <libubox/ulog.h>

void sfp_log_open(void)
{
	ulog_open(ULOG_SYSLOG | ULOG_STDIO, LOG_DAEMON, "sfp-eeprom");
}

void sfp_log_close(void)
{
	ulog_close();
}

void sfp_log(int priority, const char *fmt, ...)
{
	va_list ap;
	char buf[512];

	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	ulog(priority, "%s", buf);
}
#else
void sfp_log_open(void)
{
}

void sfp_log_close(void)
{
}

void sfp_log(int priority, const char *fmt, ...)
{
	va_list ap;

	(void)priority;
	fprintf(stderr, "sfp-eeprom: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
#endif
