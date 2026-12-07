#include <sys/ioctl.h>
/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "drv_optic_std_defs.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_dcdc_apd_interface.h"
#include "drv_optic_dcdc_core_interface.h"
#include "drv_optic_dcdc_ddr_interface.h"

int otop_main(int argc, char **argv);

int __real_open(const char *path, int flags, ...);
int __real_close(int fd);
ssize_t __real_read(int fd, void *buf, size_t count);

int __wrap_open(const char *path, int flags, ...)
{
	if (strcmp(path, "/dev/optic0") == 0)
		return 500;
	if (strcmp(path, "/sys/module/mod_optic/parameters/tx_lockout") == 0)
		return 501;
	return __real_open(path, flags);
}

int __wrap_close(int fd)
{
	if (fd == 500 || fd == 501)
		return 0;
	return __real_close(fd);
}

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
	if (fd == 501 && count >= 2) {
		memcpy(buf, "Y\n", 2);
		return 2;
	}
	return __real_read(fd, buf, count);
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list ap;
	struct optic_exchange *ex;
	if (fd != 500) {
		errno = EBADF;
		return -1;
	}
	va_start(ap, cmd);
	ex = va_arg(ap, struct optic_exchange *);
	va_end(ap);
	ex->error = 0;

	if (cmd == FIO_GOI_STATUS_GET) {
		struct optic_status *s = ex->p_data;
		memset(s, 0, sizeof(*s));
		s->goi_ready = 1;
		s->rx_enable = true;
	} else if (cmd == FIO_MM_DIE_TEMPERATURE_GET) {
		((struct optic_temperature *)ex->p_data)->temperature = 320;
	} else if (cmd == FIO_MM_LASER_TEMPERATURE_GET) {
		((struct optic_temperature *)ex->p_data)->temperature = 335;
	}
	return 0;
}

int main(void)
{
	char *a1[] = { "otop", "--batch", "--json" };
	assert(otop_main(3, a1) == 0);
	char *a2[] = { "otop", "-b", "-n", "1" };
	assert(otop_main(4, a2) == 0);
	printf("test_otop: ALL PASSED\n");
	return 0;
}
