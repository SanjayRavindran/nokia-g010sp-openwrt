/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_lan_interface.h"

int gpon_sync_main(int argc, char **argv);

static struct lan_synce_cfg g_cfg;

int __real_open(const char *path, int flags, ...);
int __real_close(int fd);

int __wrap_open(const char *path, int flags, ...)
{
	if (strcmp(path, "/dev/onu0") == 0)
		return 600;
	return __real_open(path, flags);
}

int __wrap_close(int fd)
{
	if (fd == 600)
		return 0;
	return __real_close(fd);
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list ap;
	struct fio_exchange *ex;

	if (fd != 600) {
		errno = EBADF;
		return -1;
	}
	va_start(ap, cmd);
	ex = va_arg(ap, struct fio_exchange *);
	va_end(ap);
	ex->error = 0;

	if (cmd == FIO_GPE_TOD_GET) {
		struct gpe_tod *t = ex->p_data;
		memset(t, 0, sizeof *t);
		t->year = 2026;
		t->mon = 11;
		t->mday = 7;
		t->sec_tai = 12345;
	} else if (cmd == FIO_LAN_SYNCE_CFG_SET) {
		g_cfg = *(const struct lan_synce_cfg *)ex->p_data;
	} else if (cmd == FIO_LAN_SYNCE_CFG_GET) {
		*(struct lan_synce_cfg *)ex->p_data = g_cfg;
	} else if (cmd == FIO_LAN_SYNCE_STATUS_GET) {
		struct lan_synce_status *st = ex->p_data;
		st->mode = g_cfg.mode;
		st->tx_amplitude_ok = (g_cfg.mode != LAN_SYNCE_FORCE_SQUELCH);
		st->pon_clock_locked = 0;
		st->squelched = (g_cfg.mode == LAN_SYNCE_FORCE_SQUELCH);
	}
	return 0;
}

int main(void)
{
	char *a1[] = { "gpon-sync", "tod-get", "--json" };
	assert(gpon_sync_main(3, a1) == 0);

	char *a2[] = { "gpon-sync", "synce-status", "--json" };
	assert(gpon_sync_main(3, a2) == 0);

	/* force-squelch MUST refuse without --confirm-drop-link */
	char *b1[] = { "gpon-sync", "synce-set", "force-squelch" };
	assert(gpon_sync_main(3, b1) == 2);
	assert(g_cfg.mode == LAN_SYNCE_OFF);

	char *a3[] = { "gpon-sync", "synce-set", "auto", "--squelch-on-los", "1" };
	assert(gpon_sync_main(5, a3) == 0);
	assert(g_cfg.mode == LAN_SYNCE_AUTO && g_cfg.squelch_on_los == 1);

	char *a4[] = { "gpon-sync", "synce-set", "off" };
	assert(gpon_sync_main(3, a4) == 0);
	assert(g_cfg.mode == LAN_SYNCE_OFF);

	printf("test_gpon_sync: ALL PASSED\n");
	return 0;
}
