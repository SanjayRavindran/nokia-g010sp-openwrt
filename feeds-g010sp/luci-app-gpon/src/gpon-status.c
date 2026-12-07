/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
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
	double rssi1550_mv, rf1550_mv;
	int has_vapd, vapd_en, vapd_sat;
	double vapd_v, vapd_target_v;
	int has_gtc, ds_fec_en, us_fec_en, ds_state, ds_sf_state;
	int has_ranging, ranged_en;
	uint32_t eqd_bits, preassigned_delay, random_delay;
	int has_cnt;
	struct gtc_cnt_value cnt;
	int has_pon_id, reach_extender, odn_class;
	uint16_t olt_tx_power_raw;
	uint8_t pon_id[7];
	int has_last_change;
	uint32_t last_change_s;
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
		struct gtc_ranging_val rng;
		union gtc_counter_get_u cu;
		struct gtc_pon_id pid;
		struct gtc_last_change_time lct;

		s->onu_dev = 1;
		if (!xio(onu, FIO_PLOAM_STATE_GET, &p, sizeof p) && p.curr_state <= 7)
			s->state = (int)p.curr_state;
		if (!xio(onu, FIO_GTC_STATUS_GET, &g, sizeof g)) {
			if (g.onu_id <= 255)
				s->onu_id = (int)g.onu_id;
			s->has_gtc = 1;
			s->ds_fec_en = g.ds_fec_enable ? 1 : 0;
			s->us_fec_en = g.us_fec_enable ? 1 : 0;
			s->ds_state = (int)g.ds_state;
			s->ds_sf_state = (int)g.ds_sf_state;
		}
		memset(&rng, 0, sizeof rng);
		if (!xio(onu, FIO_GTC_RANGING_GET, &rng, sizeof rng)) {
			s->has_ranging = 1;
			s->ranged_en = rng.ranged_delay_enable ? 1 : 0;
			s->eqd_bits = rng.ranged_delay;
			s->preassigned_delay = rng.preassigned_delay;
			s->random_delay = rng.random_delay;
		}
		memset(&cu, 0, sizeof cu);
		cu.in.curr = 1;
		if (!xio(onu, FIO_GTC_COUNTER_GET, &cu, sizeof cu)) {
			s->has_cnt = 1;
			s->cnt = cu.out.val;
		}
		memset(&pid, 0, sizeof pid);
		if (!xio(onu, FIO_GTC_PON_ID_GET, &pid, sizeof pid)) {
			s->has_pon_id = 1;
			s->reach_extender = pid.reach_extender_present ? 1 : 0;
			s->odn_class = (int)pid.odn_class;
			s->olt_tx_power_raw = pid.olt_tx_power;
			memcpy(s->pon_id, pid.pon_id, sizeof s->pon_id);
		}
		memset(&lct, 0, sizeof lct);
		if (!xio(onu, FIO_GTC_LAST_CHANGE_TIME_GET, &lct, sizeof lct)) {
			s->has_last_change = 1;
			s->last_change_s = lct.time;
		}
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
			s->rssi1550_mv = (ext.meas_voltage_1550_rssi * 1000.0) / vshift;
			s->rf1550_mv = (ext.meas_voltage_1550_rf * 1000.0) / vshift;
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

static const char *odn_class_str(int c)
{
	switch (c) {
	case 0: return "A";
	case 1: return "B";
	case 2: return "B+";
	case 3: return "C";
	case 4: return "C+";
	default: return NULL;
	}
}

int main(int argc, char **argv)
{
	struct sample s;
	memset(&s, 0, sizeof s);
	s.state = -1;
	s.onu_id = -1;
	s.rx = -1;
	s.temp = -1;
	s.bosa_temp = -1;
	s.bias = -1;
	s.tx_uw = -1.0;
	s.tx_lockout = -1;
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
	printf(",\"rssi1550_mv\":");
	if (s.has_ext) printf("%.2f", s.rssi1550_mv); else printf("null");
	printf(",\"rf1550_mv\":");
	if (s.has_ext) printf("%.2f", s.rf1550_mv); else printf("null");

	printf(",\"vapd_en\":");
	print_bool_or_null(s.has_vapd, s.vapd_en);
	printf(",\"vapd_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_v); else printf("null");
	printf(",\"vapd_target_v\":");
	if (s.has_vapd) printf("%.2f", s.vapd_target_v); else printf("null");
	printf(",\"vapd_sat\":");
	if (s.has_vapd) printf("%d", s.vapd_sat); else printf("null");
	printf(",\"gtc\":");
	if (!s.has_gtc) {
		printf("null");
	} else {
		const char *odn = odn_class_str(s.odn_class);
		printf("{\"ds_fec_enable\":%s,\"us_fec_enable\":%s,"
		       "\"ds_state\":%d,\"ds_sf_state\":%d",
		       s.ds_fec_en ? "true" : "false",
		       s.us_fec_en ? "true" : "false",
		       s.ds_state, s.ds_sf_state);
		printf(",\"last_change_s\":");
		if (s.has_last_change) printf("%u", s.last_change_s); else printf("null");
		if (s.has_ranging) {
			printf(",\"ranged_delay_enable\":%s,\"eqd_bits\":%u,"
			       "\"eqd_ns\":%.1f,\"preassigned_delay\":%u,\"random_delay\":%u",
			       s.ranged_en ? "true" : "false", s.eqd_bits,
			       s.eqd_bits * 0.803755, s.preassigned_delay, s.random_delay);
		} else {
			printf(",\"ranged_delay_enable\":null,\"eqd_bits\":null,"
			       "\"eqd_ns\":null,\"preassigned_delay\":null,\"random_delay\":null");
		}
		if (s.has_cnt) {
			printf(",\"bip_errors\":%" PRIu64 ",\"hec_corr\":%" PRIu64
			       ",\"hec_uncorr\":%" PRIu64 ",\"bwmap_corr\":%" PRIu64
			       ",\"bwmap_uncorr\":%" PRIu64 ",\"fec_bytes_corr\":%" PRIu64
			       ",\"fec_words_corr\":%" PRIu64 ",\"fec_words_uncorr\":%" PRIu64
			       ",\"fec_words_total\":%" PRIu64 ",\"rx_gem_frames\":%" PRIu64
			       ",\"rx_gem_bytes\":%" PRIu64 ",\"rx_gem_dropped\":%" PRIu64
			       ",\"tx_gem_frames\":%" PRIu64 ",\"tx_gem_bytes\":%" PRIu64
			       ",\"omci_drop\":%" PRIu64 ",\"allocations_total\":%" PRIu64
			       ",\"allocations_lost\":%" PRIu64,
			       s.cnt.bip, s.cnt.hec_error_corr, s.cnt.hec_error_uncorr,
			       s.cnt.bwmap_error_corr, s.cnt.bwmap_error_uncorr,
			       s.cnt.fec_error_corr, s.cnt.fec_words_corr,
			       s.cnt.fec_words_uncorr, s.cnt.fec_words_total,
			       s.cnt.rx_gem_frames_total, s.cnt.rx_gem_bytes_total,
			       s.cnt.rx_gem_frames_dropped, s.cnt.tx_gem_frames_total,
			       s.cnt.tx_gem_bytes_total, s.cnt.omci_drop,
			       s.cnt.allocations_total, s.cnt.allocations_lost);
		} else {
			printf(",\"bip_errors\":null,\"hec_corr\":null,"
			       "\"hec_uncorr\":null,\"bwmap_corr\":null,"
			       "\"bwmap_uncorr\":null,\"fec_bytes_corr\":null,"
			       "\"fec_words_corr\":null,\"fec_words_uncorr\":null,"
			       "\"fec_words_total\":null,\"rx_gem_frames\":null,"
			       "\"rx_gem_bytes\":null,\"rx_gem_dropped\":null,"
			       "\"tx_gem_frames\":null,\"tx_gem_bytes\":null,"
			       "\"omci_drop\":null,\"allocations_total\":null,"
			       "\"allocations_lost\":null");
		}
		if (s.has_pon_id) {
			printf(",\"odn_class\":\"");
			if (odn) printf("%s", odn); else printf("%d", s.odn_class);
			printf("\",\"reach_extender\":%s,\"olt_tx_power_raw\":%u,"
			       "\"pon_id\":\"%02x%02x%02x%02x%02x%02x%02x\"",
			       s.reach_extender ? "true" : "false",
			       (unsigned)s.olt_tx_power_raw,
			       s.pon_id[0], s.pon_id[1], s.pon_id[2], s.pon_id[3],
			       s.pon_id[4], s.pon_id[5], s.pon_id[6]);
		} else {
			printf(",\"odn_class\":null,\"reach_extender\":null,"
			       "\"olt_tx_power_raw\":null,\"pon_id\":null");
		}
		printf("}");
	}
	puts("}");
	return 0;
}
