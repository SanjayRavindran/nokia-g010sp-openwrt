/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * otop: Clean-room real-time optical / BOSA / DCDC / DDM monitor
 * built over Lantiq Falcon mod_optic ioctls (/dev/optic0).
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#include "drv_optic_std_defs.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_dcdc_apd_interface.h"
#include "drv_optic_dcdc_core_interface.h"
#include "drv_optic_dcdc_ddr_interface.h"

#define DEFAULT_OPTIC_DEV "/dev/optic0"
#define DEFAULT_LOCKOUT_PATH "/sys/module/mod_optic/parameters/tx_lockout"

struct otop_sample {
	int lock;
	struct optic_status st;
	struct optic_ext_status ext;
	struct optic_bosa_tx_status tx;
	struct optic_bosa_alarm alm;
	struct optic_bosa_loopmode lm;
	struct optic_dcdc_apd_status apd;
	struct optic_dcdc_core_status core;
	struct optic_dcdc_ddr_status ddr;
	struct optic_temperature die_t;
	struct optic_temperature bosa_t;
	struct optic_power rx;
};

static int xio(int fd, unsigned long cmd, void *p, uint32_t len)
{
	struct optic_exchange ex = { 0, len, p };
	return (ioctl(fd, cmd, &ex) == 0 && ex.error == 0) ? 0 : -1;
}

static int read_lockout(void)
{
	const char *path = getenv("OTOP_LOCKOUT_PATH");
	char buf[8] = {0};
	int fd = open((path && path[0]) ? path : DEFAULT_LOCKOUT_PATH, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return -1;
	if (buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1')
		return 1;
	if (buf[0] == 'N' || buf[0] == 'n' || buf[0] == '0')
		return 0;
	return -1;
}

static int sample_once(int fd, struct otop_sample *s)
{
	memset(s, 0, sizeof(*s));
	s->die_t.temperature = 0xffffu;
	s->bosa_t.temperature = 0xffffu;
	s->rx.power_val = 0xffffu;
	s->lock = read_lockout();
	if (xio(fd, FIO_GOI_STATUS_GET, &s->st, sizeof(s->st)) != 0)
		return -1;
	(void)xio(fd, FIO_GOI_EXT_STATUS_GET, &s->ext, sizeof(s->ext));
	(void)xio(fd, FIO_BOSA_TX_STATUS_GET, &s->tx, sizeof(s->tx));
	(void)xio(fd, FIO_BOSA_ALARM_STATUS_GET, &s->alm, sizeof(s->alm));
	(void)xio(fd, FIO_BOSA_LOOPMODE_GET, &s->lm, sizeof(s->lm));
	(void)xio(fd, FIO_DCDC_APD_STATUS_GET, &s->apd, sizeof(s->apd));
	(void)xio(fd, FIO_DCDC_CORE_STATUS_GET, &s->core, sizeof(s->core));
	(void)xio(fd, FIO_DCDC_DDR_STATUS_GET, &s->ddr, sizeof(s->ddr));
	(void)xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &s->die_t, sizeof(s->die_t));
	(void)xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &s->bosa_t, sizeof(s->bosa_t));
	(void)xio(fd, FIO_MM_1490_OPTICAL_POWER_GET, &s->rx, sizeof(s->rx));
	return 0;
}

static void print_sample(const struct otop_sample *s, int json, int clear_screen)
{
	double cshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT);
	double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
	double pshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_POWER);
	double bias_ma = (s->tx.tx_enable && s->lock != 1) ? (s->tx.bias_current / cshift) : 0.0;
	double mod_ma = (s->tx.tx_enable && s->lock != 1) ? (s->tx.modulation_current / cshift) : 0.0;
	double rx_mw = (s->rx.power_val != 0xffffu) ? (s->rx.power_val / pshift) : 0.0;
	double rx_dbm = (rx_mw > 1e-6) ? (10.0 * log10(rx_mw)) : -40.0;
	double die_c = (s->die_t.temperature != 0xffffu) ? ((double)s->die_t.temperature - 273.15) : -273.15;
	double bosa_c = (s->bosa_t.temperature != 0xffffu) ? ((double)s->bosa_t.temperature - 273.15) : -273.15;
	double vapd_v = s->apd.voltage / vshift;
	double vcore_v = s->core.enable ? (s->core.voltage / vshift) : 0.0;
	double vddr_v = s->ddr.enable ? (s->ddr.voltage / vshift) : 0.0;

	if (json) {
		printf("{\"goi_ready\":%u,\"tx_lockout\":%s,\"rx_enable\":%s,\"tx_enable\":%s,"
		       "\"pll_lock\":%s,\"bias_ma\":%.2f,\"mod_ma\":%.2f,\"rx_power_mw\":%.5f,"
		       "\"rx_power_dbm\":%.2f,\"die_temp_c\":%.1f,\"bosa_temp_c\":%.1f,"
		       "\"vapd_v\":%.2f,\"vcore_v\":%.2f,\"vddr_v\":%.2f,\"loop_mode\":%d,"
		       "\"los\":%s,\"lol\":%s,\"rx_overload\":%s,\"laser_overload\":%s}\n",
		       s->st.goi_ready, s->lock == 1 ? "true" : "false",
		       s->st.rx_enable ? "true" : "false",
		       (s->st.tx_enable && s->lock != 1) ? "true" : "false",
		       s->ext.pll_lock_status ? "true" : "false",
		       bias_ma, mod_ma, rx_mw, rx_dbm, die_c, bosa_c,
		       vapd_v, vcore_v, vddr_v, (int)s->lm.loop_mode,
		       s->alm.loss_of_signal ? "true" : "false",
		       s->alm.loss_of_lock ? "true" : "false",
		       s->alm.rx_overload ? "true" : "false",
		       s->alm.laser_overload ? "true" : "false");
		fflush(stdout);
		return;
	}
	if (clear_screen)
		printf("\033[H\033[J");
	printf("=== Nokia G-010S-P Optical Monitor (otop) ===\n");
	printf("GOI ready=%u mode=%u | tx_lockout=%s | rx_en=%d tx_en=%d | pll_lock=%d | loop=%d\n",
	       s->st.goi_ready, s->st.mode,
	       s->lock == 1 ? "Y" : (s->lock == 0 ? "N" : "?"),
	       s->st.rx_enable ? 1 : 0, (s->st.tx_enable && s->lock != 1) ? 1 : 0,
	       s->ext.pll_lock_status ? 1 : 0, (int)s->lm.loop_mode);
	printf("Bias=%.2f mA | Mod=%.2f mA | RX=%.5f mW (%.2f dBm)\n",
	       bias_ma, mod_ma, rx_mw, rx_dbm);
	printf("Die=%.1f C | BOSA=%.1f C | VAPD=%.2f V (sat=%u) | VCORE=%.2f V | VDDR=%.2f V\n",
	       die_c, bosa_c, vapd_v, s->apd.saturation, vcore_v, vddr_v);
	printf("Alarms: LOS=%d LOL=%d RX_OV=%d BIAS_OV=%d MOD_OV=%d LASER_OV=%d ROGUE=(%d,%d)\n",
	       s->alm.loss_of_signal, s->alm.loss_of_lock, s->alm.rx_overload,
	       s->alm.bias_overload, s->alm.modulation_overload, s->alm.laser_overload,
	       s->alm.rogue_p0, s->alm.rogue_p1);
	if (clear_screen)
		printf("[Press 'q' to quit]\n");
	fflush(stdout);
}

int otop_main(int argc, char **argv)
{
	int batch = 0, json = 0, count = -1, interval_ms = 1000, i, fd;
	const char *dev = getenv("OTOP_DEV_PATH");
	struct termios orig_tio, raw_tio;
	int tty = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--batch") == 0)
			batch = 1;
		else if (strcmp(argv[i], "--json") == 0)
			json = 1;
		else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
			count = atoi(argv[++i]);
		else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc)
			interval_ms = atoi(argv[++i]);
		else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			printf("Usage: otop [-b|--batch] [-n COUNT] [--interval MS] [--json]\n");
			return 0;
		}
	}
	if (batch && count < 0)
		count = 1;
	if (interval_ms < 100)
		interval_ms = 100;

	fd = open((dev && dev[0]) ? dev : DEFAULT_OPTIC_DEV, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "otop: cannot open /dev/optic0: %s\n", strerror(errno));
		return 1;
	}

	if (!batch && isatty(STDIN_FILENO)) {
		if (tcgetattr(STDIN_FILENO, &orig_tio) == 0) {
			raw_tio = orig_tio;
			raw_tio.c_lflag &= (tcflag_t)~(ICANON | ECHO);
			tcsetattr(STDIN_FILENO, TCSANOW, &raw_tio);
			tty = 1;
		}
	}

	while (count != 0) {
		struct otop_sample s;
		if (sample_once(fd, &s) != 0) {
			fprintf(stderr, "otop: ioctl failed\n");
			if (tty)
				tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
			close(fd);
			return 1;
		}
		print_sample(&s, json, !batch && !json);
		if (count > 0)
			count--;
		if (count == 0)
			break;

		fd_set rfds;
		struct timeval tv;
		FD_ZERO(&rfds);
		if (tty)
			FD_SET(STDIN_FILENO, &rfds);
		tv.tv_sec = interval_ms / 1000;
		tv.tv_usec = (interval_ms % 1000) * 1000;
		if (select(tty ? STDIN_FILENO + 1 : 0, tty ? &rfds : NULL, NULL, NULL, &tv) > 0 &&
		    tty && FD_ISSET(STDIN_FILENO, &rfds)) {
			char ch = 0;
			if (read(STDIN_FILENO, &ch, 1) == 1 && (ch == 'q' || ch == 'Q'))
				break;
		}
	}

	if (tty)
		tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
	close(fd);
	return 0;
}

#ifndef OTOP_TEST
int main(int argc, char **argv)
{
	return otop_main(argc, argv);
}
#endif
