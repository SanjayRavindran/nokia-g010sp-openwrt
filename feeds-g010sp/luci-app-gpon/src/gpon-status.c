/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "drv_onu_ploam_interface.h"
#include "drv_onu_gtc_interface.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_cal_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_dcdc_apd_interface.h"

struct sample {
	int state, onu_id, rx, temp, bosa_temp, bias;
	double tx_uw; /* < 0 = no data */
	int onu_dev, optic_dev;
	int tx_lockout; /* -1 unknown, 0 false, 1 true */
	int optic_state, mode, rx_enable, tx_enable, pll_lock;
	int los, lol, temp_warn, temp_crit;
	int has_ext;
	double bias_lut_ma, mod_lut_ma, rssi1490_mv, rssi1490_ua;
	int has_vapd, vapd_en, vapd_sat;
	double vapd_v, vapd_target_v;
};

struct xchg {
	int error;
	uint32_t length;
	void *p_data;
};

static int xio(int fd, unsigned long cmd, void *p, uint32_t n)
{
	struct xchg ex = { 0, n, p };

	return ioctl(fd, cmd, &ex) == 0 && ex.error == 0 ? 0 : -1;
}

static int read_tx_lockout(void)
{
	char buf[8] = {0};
	int fd = open("/sys/module/mod_optic/parameters/tx_lockout", O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0)
		return -1;
	if (buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1')
		return 1;
	if (buf[0] == 'N' || buf[0] == 'n' || buf[0] == '0')
		return 0;
	return -1;
}

static int read_hardware(struct sample *s)
{
	struct ploam_state_data_get p;
	struct gtc_status g;
	struct optic_power r;
	struct optic_temperature t;
	struct optic_bias b;
	struct optic_bosa_tx_status x;
	struct optic_ext_status ext;
	struct optic_dcdc_apd_status apd;
	int onu, optic;

	memset(&p, 0, sizeof p);
	memset(&g, 0, sizeof g);
	memset(&r, 0, sizeof r);
	memset(&t, 0, sizeof t);
	memset(&b, 0, sizeof b);
	memset(&x, 0, sizeof x);
	memset(&ext, 0, sizeof ext);
	memset(&apd, 0, sizeof apd);

	s->tx_lockout = read_tx_lockout();
	onu = open("/dev/onu0", O_RDONLY | O_CLOEXEC);
	optic = open("/dev/optic0", O_RDONLY | O_CLOEXEC);
	if (onu >= 0) {
		s->onu_dev = 1;
		if (!xio(onu, FIO_PLOAM_STATE_GET, &p, sizeof p) && p.curr_state <= 7)
			s->state = (int)p.curr_state;
		if (!xio(onu, FIO_GTC_STATUS_GET, &g, sizeof g) && g.onu_id <= 255)
			s->onu_id = (int)g.onu_id;
		close(onu);
	}
	if (optic >= 0) {
		s->optic_dev = 1;
		if (!xio(optic, FIO_GOI_EXT_STATUS_GET, &ext, sizeof ext)) {
			double vshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE_FINE);
			double cshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_CURRENT);
			s->has_ext = 1;
			s->optic_state = (int)ext.state_history[0];
			s->mode = (int)ext.mode;
			s->rx_enable = ext.rx_enable ? 1 : 0;
			s->tx_enable = ext.tx_enable ? 1 : 0;
			s->pll_lock = ext.pll_lock_status ? 1 : 0;
			s->los = ext.loss_of_signal ? 1 : 0;
			s->lol = ext.loss_of_lock ? 1 : 0;
			s->temp_warn = ext.temp_alarm_yellow ? 1 : 0;
			s->temp_crit = ext.temp_alarm_red ? 1 : 0;
			s->bias_lut_ma = ext.bias_current / cshift;
			s->mod_lut_ma = ext.modulation_current / cshift;
			s->rssi1490_mv = (ext.meas_voltage_1490_rssi * 1000.0) / vshift;
			s->rssi1490_ua = (ext.meas_current_1490_rssi * 1000.0) / vshift;
		}
		if (!xio(optic, FIO_MM_1490_OPTICAL_POWER_GET, &r, sizeof r) && r.power_val != 0xffff)
			s->rx = r.power_val;
		if (!xio(optic, FIO_MM_DIE_TEMPERATURE_GET, &t, sizeof t) && t.temperature != 0xffff)
			s->temp = t.temperature;
		memset(&t, 0, sizeof t);
		if (!xio(optic, FIO_MM_LASER_TEMPERATURE_GET, &t, sizeof t) && t.temperature != 0xffff)
			s->bosa_temp = t.temperature;
		if (!xio(optic, FIO_BOSA_TX_STATUS_GET, &x, sizeof x)) {
			if (!s->has_ext)
				s->tx_enable = x.tx_enable ? 1 : 0;
			if (x.tx_enable) {
				s->bias = x.bias_current;
				if (s->state >= 3 && s->state <= 5) {
					double cur = 1 << OPTIC_FLOAT2INTSHIFT_CURRENT;
					double pw = (double)x.slope_efficiency /
						    (1 << OPTIC_FLOAT2INTSHIFT_SLOPEEFFICIENCY) *
						    (x.bias_current / cur + 0.5 * x.modulation_current / cur -
						     x.laser_threshold / cur);
					s->tx_uw = pw > 0 ? pw : 0;
				}
			} else {
				s->bias = 0;
			}
		} else if (!xio(optic, FIO_CAL_ACT_BIAS_CURRENT_GET, &b, sizeof b) && b.bias_current != 0xffff) {
			s->bias = (s->has_ext && !s->tx_enable) ? 0 : b.bias_current;
		}
		if (!xio(optic, FIO_DCDC_APD_STATUS_GET, &apd, sizeof apd)) {
			double vshift = (double)(1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
			s->has_vapd = 1;
			s->vapd_en = apd.enable ? 1 : 0;
			s->vapd_v = apd.voltage / vshift;
			s->vapd_target_v = apd.target_voltage / vshift;
			s->vapd_sat = (int)apd.saturation;
		}
		close(optic);
	}
	return 0;
}

#ifdef GPON_STATUS_TEST
static int read_fixture(struct sample *s, const char *path)
{
	char key[32];
	int value;
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	while (fscanf(f, "%31[^=]=%d\n", key, &value) == 2) {
		if (!strcmp(key, "state")) s->state = value;
		else if (!strcmp(key, "onu_id")) s->onu_id = value;
		else if (!strcmp(key, "rx")) s->rx = value;
		else if (!strcmp(key, "temp")) s->temp = value;
		else if (!strcmp(key, "bosa_temp")) s->bosa_temp = value;
		else if (!strcmp(key, "bias")) s->bias = value;
		else if (!strcmp(key, "tx_uw")) s->tx_uw = value;
		else if (!strcmp(key, "onu_dev")) s->onu_dev = value;
		else if (!strcmp(key, "optic_dev")) s->optic_dev = value;
		else if (!strcmp(key, "tx_lockout")) s->tx_lockout = value;
		else if (!strcmp(key, "tx_enable")) { s->has_ext = 1; s->tx_enable = value; }
		else if (!strcmp(key, "rx_enable")) { s->has_ext = 1; s->rx_enable = value; }
	}
	fclose(f);
	return 0;
}
#endif

static void print_bool_or_null(int flag, int val)
{
	if (!flag) printf("null");
	else printf("%s", val ? "true" : "false");
}

int main(int argc, char **argv)
{
	struct sample s = {
		-1, -1, -1, -1, -1, -1, -1.0, 0, 0, -1,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		0.0, 0.0, 0.0, 0.0,
		0, 0, 0, 0.0, 0.0
	};
	if (argc == 2 && !strcmp(argv[1], "--json")) read_hardware(&s);
#ifdef GPON_STATUS_TEST
	else if (argc == 3 && !strcmp(argv[1], "--fixture")) {
		if (read_fixture(&s, argv[2])) return 1;
	}
#endif
	else { fprintf(stderr, "usage: gpon-status --json\n"); return 2; }

	printf("{\"onu_dev\":%s,\"optic_dev\":%s,\"ploam\":",
	       s.onu_dev ? "true" : "false", s.optic_dev ? "true" : "false");
	if (s.state >= 0 && s.state <= 7) printf("\"O%d\"", s.state); else printf("null");
	printf(",\"onu_id\":");
	if (s.onu_id >= 0 && s.onu_id <= 255) printf("%d", s.onu_id); else printf("null");
	printf(",\"rx_mw\":");
	if (s.rx >= 0 && s.rx != 65535) printf("%.4f", s.rx / 16384.0); else printf("null");
	printf(",\"tx_mw\":");
	if (s.tx_uw >= 0) printf("%.4f", s.tx_uw / 1000.0); else printf("null");
	printf(",\"temperature_c\":");
	if (s.temp > 0 && s.temp != 65535) printf("%.1f", s.temp - 273.15); else printf("null");
	printf(",\"die_temp_c\":");
	if (s.temp > 0 && s.temp != 65535) printf("%.1f", s.temp - 273.15); else printf("null");
	printf(",\"bosa_temp_c\":");
	if (s.bosa_temp > 0 && s.bosa_temp != 65535) printf("%.1f", s.bosa_temp - 273.15); else printf("null");
	printf(",\"bias_ma\":");
	if (s.bias >= 0 && s.bias != 65535) printf("%.2f", s.bias / 256.0); else printf("null");

	printf(",\"tx_lockout\":");
	print_bool_or_null(s.tx_lockout >= 0, s.tx_lockout);
	printf(",\"optic_state\":");
	if (s.has_ext) printf("%d", s.optic_state); else printf("null");
	printf(",\"mode\":");
	if (s.has_ext) printf("%d", s.mode); else printf("null");
	printf(",\"rx_enable\":");
	print_bool_or_null(s.has_ext, s.rx_enable);
	printf(",\"tx_enable\":");
	print_bool_or_null(s.has_ext, s.tx_enable);
	printf(",\"pll_lock_status\":");
	print_bool_or_null(s.has_ext, s.pll_lock);
	printf(",\"loss_of_signal\":");
	print_bool_or_null(s.has_ext, s.los);
	printf(",\"loss_of_lock\":");
	print_bool_or_null(s.has_ext, s.lol);
	printf(",\"temp_alarm_yellow\":");
	print_bool_or_null(s.has_ext, s.temp_warn);
	printf(",\"temp_alarm_red\":");
	print_bool_or_null(s.has_ext, s.temp_crit);
	printf(",\"bias_lut_ma\":");
	if (s.has_ext) printf("%.2f", s.bias_lut_ma); else printf("null");
	printf(",\"mod_lut_ma\":");
	if (s.has_ext) printf("%.2f", s.mod_lut_ma); else printf("null");
	printf(",\"rssi1490_mv\":");
	if (s.has_ext) printf("%.2f", s.rssi1490_mv); else printf("null");
	printf(",\"rssi1490_ua\":");
	if (s.has_ext) printf("%.2f", s.rssi1490_ua); else printf("null");

	printf(",\"vapd_en\":");
	print_bool_or_null(s.has_vapd, s.vapd_en);
	printf(",\"vapd_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_v); else printf("null");
	printf(",\"vapd_target_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_target_v); else printf("null");
	printf(",\"vapd_sat\":");
	if (s.has_vapd) printf("%d", s.vapd_sat); else printf("null");
	puts("}");
	return 0;
}
