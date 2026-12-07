/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * gpon-cal: Clean-room optical calibration, BERT, and diagnostic CLI
 * built directly over Lantiq Falcon mod_optic ioctls (/dev/optic0).
 *
 * Safety: Any subcommand capable of driving laser TX currents or active
 * calibration sequences requires BOTH --allow-tx AND tx_lockout != Y/1.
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
#include <unistd.h>

#include "drv_optic_std_defs.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_cal_interface.h"
#include "drv_optic_bert_interface.h"
#include "drv_optic_dcdc_apd_interface.h"
#include "drv_optic_dcdc_core_interface.h"
#include "drv_optic_dcdc_ddr_interface.h"

#define DEFAULT_OPTIC_DEV "/dev/optic0"
#define DEFAULT_LOCKOUT_PATH "/sys/module/mod_optic/parameters/tx_lockout"

static const char *optic_dev_path(void)
{
	const char *p = getenv("GPON_CAL_DEV_PATH");
	return (p && p[0]) ? p : DEFAULT_OPTIC_DEV;
}

static const char *lockout_path(void)
{
	const char *p = getenv("GPON_CAL_LOCKOUT_PATH");
	return (p && p[0]) ? p : DEFAULT_LOCKOUT_PATH;
}

static int read_tx_lockout(void)
{
	char buf[16] = {0};
	int fd = open(lockout_path(), O_RDONLY);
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

static int optic_xio(int fd, unsigned long cmd, void *data, uint32_t len)
{
	struct optic_exchange ex;

	ex.error = 0;
	ex.length = len;
	ex.p_data = data;
	if (ioctl(fd, cmd, &ex) < 0)
		return -1;
	if (ex.error != 0)
		return -2;
	return 0;
}

static double mw_to_dbm(double mw)
{
	if (mw <= 1e-6)
		return -40.0;
	return 10.0 * log10(mw);
}

static const char *loop_mode_str(enum optic_bosa_loop_mode m)
{
	switch (m) {
	case OPTIC_BOSA_NOLOOP: return "noloop";
	case OPTIC_BOSA_OPENLOOP: return "openloop";
	case OPTIC_BOSA_DUALLOOP: return "dualloop";
	case OPTIC_BOSA_COMBILOOP: return "combiloop";
	default: return "unknown";
	}
}

static int guard_active_tx(int allow_tx)
{
	int lock = read_tx_lockout();

	if (lock == 1) {
		fprintf(stderr,
			"REFUSED: mod_optic tx_lockout=Y is active (laser hardware-locked OFF)\n");
		return 2;
	}
	if (lock < 0) {
		fprintf(stderr,
			"REFUSED: cannot verify mod_optic tx_lockout state\n");
		return 2;
	}
	if (!allow_tx) {
		fprintf(stderr,
			"REFUSED: active TX/calibration command requires explicit --allow-tx flag\n");
		return 2;
	}
	return 0;
}

static int cmd_status(int fd, int json)
{
	struct optic_status st;
	struct optic_ext_status ext;
	struct optic_bosa_tx_status tx;
	struct optic_bosa_alarm alm;
	struct optic_dcdc_apd_status apd;
	struct optic_dcdc_core_status core;
	struct optic_dcdc_ddr_status ddr;
	struct optic_temperature die_t, bosa_t;
	struct optic_power rx1490;
	int lock = read_tx_lockout();
	int have_ext = 0, have_tx = 0, have_alm = 0, have_apd = 0;
	int have_core = 0, have_ddr = 0, have_die = 0, have_bosa = 0, have_rx = 0;
	double cshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT);
	double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
	double pshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_POWER);

	memset(&st, 0, sizeof(st));
	memset(&ext, 0, sizeof(ext));
	memset(&tx, 0, sizeof(tx));
	memset(&alm, 0, sizeof(alm));
	memset(&apd, 0, sizeof(apd));
	memset(&core, 0, sizeof(core));
	memset(&ddr, 0, sizeof(ddr));
	memset(&die_t, 0, sizeof(die_t));
	memset(&bosa_t, 0, sizeof(bosa_t));
	memset(&rx1490, 0, sizeof(rx1490));

	if (optic_xio(fd, FIO_GOI_STATUS_GET, &st, sizeof(st)) != 0) {
		fprintf(stderr, "gpon-cal: FIO_GOI_STATUS_GET failed\n");
		return 1;
	}
	have_ext = (optic_xio(fd, FIO_GOI_EXT_STATUS_GET, &ext, sizeof(ext)) == 0);
	have_tx = (optic_xio(fd, FIO_BOSA_TX_STATUS_GET, &tx, sizeof(tx)) == 0);
	have_alm = (optic_xio(fd, FIO_BOSA_ALARM_STATUS_GET, &alm, sizeof(alm)) == 0);
	have_apd = (optic_xio(fd, FIO_DCDC_APD_STATUS_GET, &apd, sizeof(apd)) == 0);
	have_core = (optic_xio(fd, FIO_DCDC_CORE_STATUS_GET, &core, sizeof(core)) == 0);
	have_ddr = (optic_xio(fd, FIO_DCDC_DDR_STATUS_GET, &ddr, sizeof(ddr)) == 0);
	have_die = (optic_xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &die_t, sizeof(die_t)) == 0 &&
		    die_t.temperature != 0xffffu);
	have_bosa = (optic_xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &bosa_t, sizeof(bosa_t)) == 0 &&
		     bosa_t.temperature != 0xffffu);
	have_rx = (optic_xio(fd, FIO_MM_1490_OPTICAL_POWER_GET, &rx1490, sizeof(rx1490)) == 0 &&
		   rx1490.power_val != 0xffffu);

	double bias_ma = (have_tx && tx.tx_enable) ? (tx.bias_current / cshift) : 0.0;
	double mod_ma = (have_tx && tx.tx_enable) ? (tx.modulation_current / cshift) : 0.0;
	double rx_mw = have_rx ? (rx1490.power_val / pshift) : 0.0;
	double die_c = have_die ? ((double)die_t.temperature - 273.15) : -273.15;
	double bosa_c = have_bosa ? ((double)bosa_t.temperature - 273.15) : -273.15;

	if (json) {
		printf("{\"goi_ready\":%u,\"mode\":%u,\"tx_lockout\":%s,"
		       "\"rx_enable\":%s,\"tx_enable\":%s,\"los\":%s,"
		       "\"pll_lock\":%s,\"bias_ma\":%.2f,\"mod_ma\":%.2f,"
		       "\"rx_power_dbm\":%.2f,\"die_temp_c\":%.1f,\"bosa_temp_c\":%.1f,"
		       "\"vapd_v\":%.2f,\"vcore_v\":%.2f,\"vddr_v\":%.2f,"
		       "\"alarms\":{\"los\":%s,\"lol\":%s,\"rx_overload\":%s,"
		       "\"bias_overload\":%s,\"mod_overload\":%s,\"laser_overload\":%s,"
		       "\"rogue_p0\":%s,\"rogue_p1\":%s}}\n",
		       st.goi_ready, st.mode, lock == 1 ? "true" : "false",
		       st.rx_enable ? "true" : "false",
		       (st.tx_enable && lock != 1) ? "true" : "false",
		       st.loss_of_signal ? "true" : "false",
		       (have_ext && ext.pll_lock_status) ? "true" : "false",
		       bias_ma, mod_ma,
		       have_rx ? mw_to_dbm(rx_mw) : -40.0,
		       die_c, bosa_c,
		       have_apd ? (apd.voltage / vshift) : 0.0,
		       (have_core && core.enable) ? (core.voltage / vshift) : 0.0,
		       (have_ddr && ddr.enable) ? (ddr.voltage / vshift) : 0.0,
		       (have_alm && alm.loss_of_signal) ? "true" : "false",
		       (have_alm && alm.loss_of_lock) ? "true" : "false",
		       (have_alm && alm.rx_overload) ? "true" : "false",
		       (have_alm && alm.bias_overload) ? "true" : "false",
		       (have_alm && alm.modulation_overload) ? "true" : "false",
		       (have_alm && alm.laser_overload) ? "true" : "false",
		       (have_alm && alm.rogue_p0) ? "true" : "false",
		       (have_alm && alm.rogue_p1) ? "true" : "false");
	} else {
		printf("GOI ready=%u mode=%u tx_lockout=%s rx_en=%d tx_en=%d los=%d pll_lock=%d\n",
		       st.goi_ready, st.mode,
		       lock == 1 ? "Y" : (lock == 0 ? "N" : "?"),
		       st.rx_enable ? 1 : 0, (st.tx_enable && lock != 1) ? 1 : 0,
		       st.loss_of_signal ? 1 : 0, (have_ext && ext.pll_lock_status) ? 1 : 0);
		printf("TX bias=%.2f mA mod=%.2f mA | RX=%.2f dBm (%.4f mW)\n",
		       bias_ma, mod_ma, have_rx ? mw_to_dbm(rx_mw) : -40.0, rx_mw);
		printf("Temp die=%.1f C bosa=%.1f C | VAPD=%.2f V VCORE=%.2f V VDDR=%.2f V\n",
		       die_c, bosa_c,
		       have_apd ? (apd.voltage / vshift) : 0.0,
		       (have_core && core.enable) ? (core.voltage / vshift) : 0.0,
		       (have_ddr && ddr.enable) ? (ddr.voltage / vshift) : 0.0);
		if (have_alm) {
			printf("Alarms: los=%d lol=%d rx_ov=%d bias_ov=%d mod_ov=%d laser_ov=%d rogue=(%d,%d)\n",
			       alm.loss_of_signal, alm.loss_of_lock, alm.rx_overload,
			       alm.bias_overload, alm.modulation_overload, alm.laser_overload,
			       alm.rogue_p0, alm.rogue_p1);
		}
	}
	return 0;
}

static int cmd_self_test(int fd, int json)
{
	struct optic_status st;
	struct optic_ext_status ext;
	struct optic_bosa_alarm alm;
	struct optic_dcdc_apd_status apd;
	struct optic_temperature die_t, bosa_t;
	int lock = read_tx_lockout();
	double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
	int ioctl_ok, pll_ok, apd_ok, thermal_ok, no_hw_alarm, pass;
	double vapd = 0.0, die_c = 0.0, bosa_c = 0.0;

	memset(&st, 0, sizeof(st));
	memset(&ext, 0, sizeof(ext));
	memset(&alm, 0, sizeof(alm));
	memset(&apd, 0, sizeof(apd));
	memset(&die_t, 0, sizeof(die_t));
	memset(&bosa_t, 0, sizeof(bosa_t));

	ioctl_ok = (optic_xio(fd, FIO_GOI_STATUS_GET, &st, sizeof(st)) == 0 &&
		    optic_xio(fd, FIO_GOI_EXT_STATUS_GET, &ext, sizeof(ext)) == 0 &&
		    optic_xio(fd, FIO_BOSA_ALARM_STATUS_GET, &alm, sizeof(alm)) == 0 &&
		    optic_xio(fd, FIO_DCDC_APD_STATUS_GET, &apd, sizeof(apd)) == 0 &&
		    optic_xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &die_t, sizeof(die_t)) == 0 &&
		    optic_xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &bosa_t, sizeof(bosa_t)) == 0);
	if (!ioctl_ok) {
		if (json)
			printf("{\"pass\":false,\"error\":\"ioctl_failed\"}\n");
		else
			fprintf(stderr, "SELF-TEST FAIL: /dev/optic0 ioctl read failed\n");
		return 1;
	}
	vapd = apd.voltage / vshift;
	die_c = (double)die_t.temperature - 273.15;
	bosa_c = (double)bosa_t.temperature - 273.15;

	pll_ok = ext.pll_lock_status ? 1 : 0;
	apd_ok = (!apd.enable || (vapd >= 20.0 && vapd <= 75.0));
	thermal_ok = (die_t.temperature != 0xffffu && die_c >= -10.0 && die_c <= 95.0 &&
		      (bosa_t.temperature == 0xffffu || (bosa_c >= -10.0 && bosa_c <= 95.0)));
	no_hw_alarm = !(alm.rx_overload || alm.bias_overload || alm.modulation_overload ||
			alm.laser_overload || alm.rogue_p0 || alm.rogue_p1);
	pass = ioctl_ok && pll_ok && apd_ok && thermal_ok && no_hw_alarm;

	if (json) {
		printf("{\"pass\":%s,\"ioctl_ok\":%s,\"pll_lock\":%s,\"apd_ok\":%s,"
		       "\"thermal_ok\":%s,\"no_hw_alarm\":%s,\"fiber_los\":%s,"
		       "\"tx_lockout\":%s,\"vapd_v\":%.2f,\"die_temp_c\":%.1f,"
		       "\"bosa_temp_c\":%.1f}\n",
		       pass ? "true" : "false",
		       ioctl_ok ? "true" : "false",
		       pll_ok ? "true" : "false",
		       apd_ok ? "true" : "false",
		       thermal_ok ? "true" : "false",
		       no_hw_alarm ? "true" : "false",
		       alm.loss_of_signal ? "true" : "false",
		       lock == 1 ? "true" : "false",
		       vapd, die_c, bosa_c);
	} else {
		printf("SELF-TEST %s (pll=%d apd=%.2fV die=%.1fC bosa=%.1fC fiber_los=%d tx_lockout=%s)\n",
		       pass ? "PASS" : "FAIL", pll_ok, vapd, die_c, bosa_c,
		       alm.loss_of_signal ? 1 : 0, lock == 1 ? "Y" : "N");
	}
	return pass ? 0 : 1;
}

static int dump_one_table(int fd, enum optic_tabletype type, const char *name)
{
	static const struct {
		enum optic_tableval_quality q;
		const char *label;
	} quals[] = {
		{ OPTIC_TABLEQUAL_STORE,   "store" },
		{ OPTIC_TABLEQUAL_MEAS,    "meas" },
		{ OPTIC_TABLEQUAL_CALC,    "calc" },
		{ OPTIC_TABLEQUAL_FIXSET,  "fix" },
		{ OPTIC_TABLEQUAL_INTERP,  "interp" },
		{ OPTIC_TABLEQUAL_EXTRAP,  "extrap" },
		{ OPTIC_TABLEQUAL_BORDER,  "border" },
		{ OPTIC_TABLEQUAL_INITIAL, "init" },
	};
	union optic_transfer_table_get t;
	uint8_t buf[300 * sizeof(struct optic_tt_ibiasimod)];
	unsigned int total = 0, shown = 0;
	size_t qi;
	uint16_t i;
	int any_ok = 0;

	for (qi = 0; qi < sizeof(quals) / sizeof(quals[0]); qi++) {
		memset(&t, 0, sizeof(t));
		t.in.table_type = type;
		t.in.quality = quals[qi].q;
		t.in.table_depth = 300;
		t.in.p_data = buf;
		if (optic_xio(fd, FIO_GOI_TABLE_GET, &t, sizeof(t)) != 0)
			continue;
		any_ok = 1;
		if (t.out.table_depth == 0)
			continue;
		if (total == 0)
			printf("table %-12s :", name);
		printf(" %s=%u", quals[qi].label, t.out.table_depth);
		total += t.out.table_depth;
	}
	if (!any_ok) {
		printf("table %-12s : unavailable\n", name);
		return 0;
	}
	if (total == 0) {
		printf("table %-12s : 0 entries\n", name);
		return 0;
	}
	printf(" (total=%u)\n", total);

	for (qi = 0; qi < sizeof(quals) / sizeof(quals[0]) && shown < 8; qi++) {
		memset(&t, 0, sizeof(t));
		t.in.table_type = type;
		t.in.quality = quals[qi].q;
		t.in.table_depth = 300;
		t.in.p_data = buf;
		if (optic_xio(fd, FIO_GOI_TABLE_GET, &t, sizeof(t)) != 0)
			continue;
		for (i = 0; i < t.out.table_depth && shown < 8; i++, shown++) {
			if (type == OPTIC_TABLETYPE_IBIASIMOD) {
				const struct optic_tt_ibiasimod *e =
					(const struct optic_tt_ibiasimod *)buf + i;
				printf("  [%u] T=%uK ibias=(%.2f,%.2f,%.2f) imod=(%.2f,%.2f,%.2f) q=%u\n",
				       shown, e->temp,
				       e->ibias[0] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->ibias[1] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->ibias[2] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->imod[0] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->imod[1] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->imod[2] / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->quality);
			} else if (type == OPTIC_TABLETYPE_VAPD) {
				const struct optic_tt_vapd *e =
					(const struct optic_tt_vapd *)buf + i;
				printf("  [%u] T=%uK vref=%.2fV sat=%u q=%u\n", shown, e->temp,
				       e->vref / (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE),
				       e->sat, e->quality);
			} else if (type == OPTIC_TABLETYPE_LASERREF) {
				const struct optic_tt_laserref *e =
					(const struct optic_tt_laserref *)buf + i;
				printf("  [%u] T=%uK ith=%.2fmA se=%.2fuW/mA q=%u\n", shown, e->temp,
				       e->ith / (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT),
				       e->se / (double)(1u << OPTIC_FLOAT2INTSHIFT_SLOPEEFFICIENCY),
				       e->quality);
			} else if (type == OPTIC_TABLETYPE_TEMPTRANS) {
				const struct optic_tt_temptrans *e =
					(const struct optic_tt_temptrans *)buf + i;
				printf("  [%u] T=%uK Tcorr=%uK q=%u\n",
				       shown, e->temp, e->temp_corr, e->quality);
			} else {
				const struct optic_tt_factor *e =
					(const struct optic_tt_factor *)buf + i;
				printf("  [%u] T=%uK factor=%.4f q=%u\n", shown, e->temp,
				       e->corr_factor / (double)(1u << OPTIC_FLOAT2INTSHIFT_CORRFACTOR),
				       e->quality);
			}
		}
	}
	return 0;
}

static int cmd_tables_dump(int fd, const char *filter)
{
	struct {
		const char *name;
		enum optic_tabletype type;
	} tabs[] = {
		{ "laserref", OPTIC_TABLETYPE_LASERREF },
		{ "ibiasimod", OPTIC_TABLETYPE_IBIASIMOD },
		{ "vapd", OPTIC_TABLETYPE_VAPD },
		{ "mpdresp", OPTIC_TABLETYPE_MPDRESP },
		{ "rssi1490", OPTIC_TABLETYPE_RSSI1490 },
		{ "rf1550", OPTIC_TABLETYPE_RF1550 },
		{ "pth", OPTIC_TABLETYPE_PTH },
		{ "temptrans", OPTIC_TABLETYPE_TEMPTRANS },
	};
	size_t i;

	for (i = 0; i < sizeof(tabs) / sizeof(tabs[0]); i++) {
		if (!filter || strcmp(filter, tabs[i].name) == 0)
			dump_one_table(fd, tabs[i].type, tabs[i].name);
	}
	return 0;
}

static int cmd_measure(int fd, unsigned int samples, int json)
{
	unsigned int i, ok_die = 0, ok_bosa = 0, ok_apd = 0, ok_rx = 0;
	double sum_die = 0, sum_bosa = 0, sum_apd = 0, sum_rx = 0;
	struct optic_bosa_powerlevel pwr;
	struct optic_bosa_loopmode lm;
	double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
	double pshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_POWER);

	if (samples == 0)
		samples = 1;
	if (samples > 100)
		samples = 100;

	memset(&pwr, 0, sizeof(pwr));
	memset(&lm, 0, sizeof(lm));
	(void)optic_xio(fd, FIO_BOSA_POWERLEVEL_GET, &pwr, sizeof(pwr));
	(void)optic_xio(fd, FIO_BOSA_LOOPMODE_GET, &lm, sizeof(lm));

	for (i = 0; i < samples; i++) {
		struct optic_temperature t;
		struct optic_dcdc_apd_status apd;
		struct optic_power rx;

		if (optic_xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &t, sizeof(t)) == 0 &&
		    t.temperature != 0xffffu) {
			sum_die += (double)t.temperature - 273.15;
			ok_die++;
		}
		if (optic_xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &t, sizeof(t)) == 0 &&
		    t.temperature != 0xffffu) {
			sum_bosa += (double)t.temperature - 273.15;
			ok_bosa++;
		}
		if (optic_xio(fd, FIO_DCDC_APD_STATUS_GET, &apd, sizeof(apd)) == 0) {
			sum_apd += apd.voltage / vshift;
			ok_apd++;
		}
		if (optic_xio(fd, FIO_MM_1490_OPTICAL_POWER_GET, &rx, sizeof(rx)) == 0 &&
		    rx.power_val != 0xffffu) {
			sum_rx += rx.power_val / pshift;
			ok_rx++;
		}
	}

	double avg_die = ok_die ? sum_die / ok_die : -273.15;
	double avg_bosa = ok_bosa ? sum_bosa / ok_bosa : -273.15;
	double avg_apd = ok_apd ? sum_apd / ok_apd : 0.0;
	double avg_rx = ok_rx ? sum_rx / ok_rx : 0.0;

	if (json) {
		printf("{\"samples\":%u,\"die_temp_c\":%.2f,\"bosa_temp_c\":%.2f,"
		       "\"vapd_v\":%.2f,\"rx_power_mw\":%.5f,\"rx_power_dbm\":%.2f,"
		       "\"powerlevel\":%d,\"loop_mode\":\"%s\"}\n",
		       samples, avg_die, avg_bosa, avg_apd, avg_rx,
		       ok_rx ? mw_to_dbm(avg_rx) : -40.0,
		       (int)pwr.powerlevel, loop_mode_str(lm.loop_mode));
	} else {
		printf("samples=%u die=%.2fC bosa=%.2fC vapd=%.2fV rx=%.5fmW (%.2fdBm) pwr_lvl=%d loop=%s\n",
		       samples, avg_die, avg_bosa, avg_apd, avg_rx,
		       ok_rx ? mw_to_dbm(avg_rx) : -40.0,
		       (int)pwr.powerlevel, loop_mode_str(lm.loop_mode));
	}
	return 0;
}

static int cmd_bert_status(int fd, int json)
{
	struct optic_bert_status st;
	struct optic_bert_cfg cfg;

	memset(&st, 0, sizeof(st));
	memset(&cfg, 0, sizeof(cfg));
	if (optic_xio(fd, FIO_BERT_STATUS_GET, &st, sizeof(st)) != 0) {
		fprintf(stderr, "gpon-cal: FIO_BERT_STATUS_GET failed\n");
		return 1;
	}
	(void)optic_xio(fd, FIO_BERT_CFG_GET, &cfg, sizeof(cfg));
	if (json) {
		printf("{\"bert_enable\":%s,\"word_cnt\":%u,\"error_cnt\":%u,"
		       "\"prbs_type\":%u,\"loop_enable\":%s}\n",
		       st.bert_enable ? "true" : "false", st.word_cnt, st.error_cnt,
		       cfg.prbs_type, cfg.loop_enable ? "true" : "false");
	} else {
		printf("BERT enable=%d prbs=%u loop=%d words=%u errors=%u\n",
		       st.bert_enable ? 1 : 0, cfg.prbs_type, cfg.loop_enable ? 1 : 0,
		       st.word_cnt, st.error_cnt);
	}
	return 0;
}

static int cmd_ddm(int fd, int json)
{
	struct optic_ext_status ext;
	struct optic_dcdc_apd_status apd;
	struct optic_dcdc_core_status core;
	struct optic_temperature die_t, bosa_t;
	struct optic_power rx;
	double cshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_CURRENT);
	double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);
	double pshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_POWER);
	int lock = read_tx_lockout();

	memset(&ext, 0, sizeof(ext));
	memset(&apd, 0, sizeof(apd));
	memset(&core, 0, sizeof(core));
	memset(&die_t, 0, sizeof(die_t));
	memset(&bosa_t, 0, sizeof(bosa_t));
	memset(&rx, 0, sizeof(rx));

	(void)optic_xio(fd, FIO_GOI_EXT_STATUS_GET, &ext, sizeof(ext));
	(void)optic_xio(fd, FIO_DCDC_APD_STATUS_GET, &apd, sizeof(apd));
	(void)optic_xio(fd, FIO_DCDC_CORE_STATUS_GET, &core, sizeof(core));
	(void)optic_xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &die_t, sizeof(die_t));
	(void)optic_xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &bosa_t, sizeof(bosa_t));
	(void)optic_xio(fd, FIO_MM_1490_OPTICAL_POWER_GET, &rx, sizeof(rx));

	double temp_c = (bosa_t.temperature != 0xffffu && bosa_t.temperature > 0) ?
			((double)bosa_t.temperature - 273.15) :
			((die_t.temperature != 0xffffu && die_t.temperature > 0) ?
			 ((double)die_t.temperature - 273.15) : -273.15);
	double bias_ma = (ext.tx_enable && lock != 1) ? (ext.bias_current / cshift) : 0.0;
	double rx_mw = (rx.power_val != 0xffffu) ? (rx.power_val / pshift) : 0.0;
	double vapd_v = apd.voltage / vshift;
	double vcc_v = core.enable ? (core.voltage / vshift) : 0.0;

	if (json) {
		printf("{\"temp_c\":%.1f,\"vcore_v\":%.2f,\"vapd_v\":%.2f,"
		       "\"tx_bias_ma\":%.2f,\"rx_power_dbm\":%.2f,\"tx_lockout\":%s}\n",
		       temp_c, vcc_v, vapd_v, bias_ma, mw_to_dbm(rx_mw),
		       lock == 1 ? "true" : "false");
	} else {
		printf("SFF-8472 DDM: temp=%.1fC vcore=%.2fV vapd=%.2fV tx_bias=%.2fmA rx=%.2fdBm tx_lockout=%s\n",
		       temp_c, vcc_v, vapd_v, bias_ma, mw_to_dbm(rx_mw),
		       lock == 1 ? "Y" : "N");
	}
	return 0;
}

static int cmd_fuses(int fd, int json)
{
	struct optic_fusing f;

	memset(&f, 0, sizeof(f));
	if (optic_xio(fd, FIO_CAL_FUSES_GET, &f, sizeof(f)) != 0) {
		fprintf(stderr, "gpon-cal: FIO_CAL_FUSES_GET failed\n");
		return 1;
	}
	if (json) {
		printf("{\"format\":%u,\"vcal_mm20\":%u,\"vcal_mm100\":%u,"
		       "\"vcal_mm400\":%u,\"rcal_mm\":%u,\"temp_mm\":%u,"
		       "\"tbgp\":%u,\"vbgp\":%u,\"irefbgp\":%u,"
		       "\"gain_dac_drive\":%u,\"gain_dac_bias\":%u,"
		       "\"offset_dcdc_ddr\":%u,\"gain_dcdc_ddr\":%u,"
		       "\"offset_dcdc_core\":%d,\"gain_dcdc_core\":%u,"
		       "\"offset_dcdc_apd\":%d,\"gain_dcdc_apd\":%u}\n",
		       (unsigned)f.format, (unsigned)f.vcal_mm20,
		       (unsigned)f.vcal_mm100, (unsigned)f.vcal_mm400,
		       (unsigned)f.rcal_mm, (unsigned)f.temp_mm,
		       (unsigned)f.tbgp, (unsigned)f.vbgp, (unsigned)f.irefbgp,
		       (unsigned)f.gain_dac_drive, (unsigned)f.gain_dac_bias,
		       (unsigned)f.offset_dcdc_ddr, (unsigned)f.gain_dcdc_ddr,
		       (int)f.offset_dcdc_core, (unsigned)f.gain_dcdc_core,
		       (int)f.offset_dcdc_apd, (unsigned)f.gain_dcdc_apd);
	} else {
		printf("Silicon eFuses (format=%u):\n", (unsigned)f.format);
		printf("  MM/ADC  : vcal_mm20=%u vcal_mm100=%u vcal_mm400=%u rcal_mm=%u temp_mm=%u\n",
		       (unsigned)f.vcal_mm20, (unsigned)f.vcal_mm100,
		       (unsigned)f.vcal_mm400, (unsigned)f.rcal_mm,
		       (unsigned)f.temp_mm);
		printf("  Bandgap : tbgp=%u vbgp=%u irefbgp=%u gain_dac_drive=%u gain_dac_bias=%u\n",
		       (unsigned)f.tbgp, (unsigned)f.vbgp, (unsigned)f.irefbgp,
		       (unsigned)f.gain_dac_drive, (unsigned)f.gain_dac_bias);
		printf("  DCDC    : ddr(off=%u,gain=%u) core(off=%d,gain=%u) apd(off=%d,gain=%u)\n",
		       (unsigned)f.offset_dcdc_ddr, (unsigned)f.gain_dcdc_ddr,
		       (int)f.offset_dcdc_core, (unsigned)f.gain_dcdc_core,
		       (int)f.offset_dcdc_apd, (unsigned)f.gain_dcdc_apd);
	}
	return 0;
}

static int cmd_active_op(int fd, const char *cmd, int argc, char **argv, int allow_tx)
{
	int g = guard_active_tx(allow_tx);
	struct optic_range_config rng;

	if (g != 0)
		return g;

	memset(&rng, 0, sizeof(rng));
	if (optic_xio(fd, FIO_GOI_RANGE_CFG_GET, &rng, sizeof(rng)) != 0) {
		fprintf(stderr, "gpon-cal: FIO_GOI_RANGE_CFG_GET failed\n");
		return 1;
	}

	if (strcmp(cmd, "cal-init") == 0) {
		if (optic_xio(fd, FIO_CAL_DEBUG_ENABLE, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: calibration debug mode enabled\n");
		return 0;
	}
	if (strcmp(cmd, "cal-exit") == 0) {
		if (optic_xio(fd, FIO_CAL_DEBUG_DISABLE, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: calibration debug mode disabled\n");
		return 0;
	}
	if (strcmp(cmd, "mpd-offset") == 0) {
		if (optic_xio(fd, FIO_CAL_MPD_TIA_OFFSET_FIND, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: MPD TIA offset calibration complete\n");
		return 0;
	}
	if (strcmp(cmd, "mpd-gain") == 0) {
		if (optic_xio(fd, FIO_CAL_MPD_CFRATIO_FIND, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: MPD coarse/fine ratio calibration complete\n");
		return 0;
	}
	if (strcmp(cmd, "mpd-level") == 0) {
		union optic_level_find lf;
		memset(&lf, 0, sizeof(lf));
		lf.in.offset_cancellation = true;
		lf.in.calibrate_p0 = true;
		lf.in.calibrate_p1 = true;
		if (optic_xio(fd, FIO_CAL_MPD_LEVEL_FIND, &lf, sizeof(lf)) != 0)
			return 1;
		printf("gpon-cal: MPD levels P0=%d P1=%d\n", lf.out.level_p0, lf.out.level_p1);
		return 0;
	}
	if (strcmp(cmd, "rssi-dark") == 0) {
		if (optic_xio(fd, FIO_CAL_MM_DARK_CORR_FIND, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: RSSI 1490 dark current calibration complete\n");
		return 0;
	}
	if (strcmp(cmd, "rssi-offset") == 0) {
		if (optic_xio(fd, FIO_CAL_RX_OFFSET_FIND, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: RX offset cancellation complete\n");
		return 0;
	}
	if (strcmp(cmd, "bert-start") == 0) {
		struct optic_bert_cfg cfg;
		const char *pat = "prbs7";
		int loop = 0, i;
		uint8_t prbs = 7;

		memset(&cfg, 0, sizeof(cfg));
		for (i = 0; i < argc; i++) {
			if (strcmp(argv[i], "--loopback") == 0)
				loop = 1;
			else if (argv[i][0] != '-')
				pat = argv[i];
		}
		if (strcmp(pat, "prbs7") == 0) prbs = OPTIC_BERT_PRBS7;
		else if (strcmp(pat, "prbs15") == 0) prbs = OPTIC_BERT_PRBS15;
		else if (strcmp(pat, "prbs23") == 0) prbs = OPTIC_BERT_PRBS23;
		else if (strcmp(pat, "prbs31") == 0) prbs = OPTIC_BERT_PRBS31;
		else {
			fprintf(stderr, "Unknown PRBS pattern: %s\n", pat);
			return 1;
		}
		cfg.pattern_mode = 0;
		cfg.prbs_type = prbs;
		cfg.datarate_tx_high = false;
		cfg.datarate_rx_high = true;
		cfg.loop_enable = (loop != 0);
		if (optic_xio(fd, FIO_BERT_CFG_SET, &cfg, sizeof(cfg)) != 0 ||
		    optic_xio(fd, FIO_BERT_ENABLE, NULL, 0) != 0)
			return 1;
		printf("gpon-cal: BERT started pattern=%s loopback=%d\n", pat, loop);
		return 0;
	}
	if (strcmp(cmd, "bert-stop") == 0)
		return optic_xio(fd, FIO_BERT_DISABLE, NULL, 0) == 0 ? 0 : 1;
	if (strcmp(cmd, "bert-sync") == 0)
		return optic_xio(fd, FIO_BERT_SYNC, NULL, 0) == 0 ? 0 : 1;
	if (strcmp(cmd, "tx-dac") == 0) {
		struct optic_bias b;
		struct optic_mod m;
		unsigned long bv = 0, mv = 0;
		int pos = 0, i;

		for (i = 0; i < argc; i++) {
			if (argv[i][0] == '-')
				continue;
			if (pos == 0) bv = strtoul(argv[i], NULL, 0);
			else if (pos == 1) mv = strtoul(argv[i], NULL, 0);
			pos++;
		}
		if (pos < 2) {
			fprintf(stderr, "Usage: gpon-cal tx-dac <bias> <mod> --allow-tx\n");
			return 1;
		}
		if (rng.ibias_max && bv > rng.ibias_max)
			bv = rng.ibias_max;
		if (rng.imod_max && mv > rng.imod_max)
			mv = rng.imod_max;
		if (rng.ibiasimod_max && bv + mv > rng.ibiasimod_max) {
			fprintf(stderr, "REFUSED: bias+mod (%lu) exceeds range limit %u\n",
				bv + mv, rng.ibiasimod_max);
			return 1;
		}
		b.bias_current = (uint16_t)bv;
		m.modulation_current = (uint16_t)mv;
		if (optic_xio(fd, FIO_CAL_INIT_BIAS_CURRENT_SET, &b, sizeof(b)) != 0 ||
		    optic_xio(fd, FIO_CAL_INIT_MOD_CURRENT_SET, &m, sizeof(m)) != 0)
			return 1;
		printf("gpon-cal: set bias=%u mod=%u\n", b.bias_current, m.modulation_current);
		return 0;
	}
	if (strcmp(cmd, "vapd-set") == 0) {
		struct optic_voltage v;
		unsigned long mv = 0;
		double volts;
		uint16_t raw;
		int i, found = 0;

		for (i = 0; i < argc; i++) {
			if (argv[i][0] != '-') {
				mv = strtoul(argv[i], NULL, 0);
				found = 1;
				break;
			}
		}
		if (!found) {
			fprintf(stderr, "Usage: gpon-cal vapd-set <mv> --allow-tx\n");
			return 1;
		}
		volts = (double)mv / 1000.0;
		raw = (uint16_t)(volts * (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE));
		if (rng.vapd_min && raw < rng.vapd_min)
			raw = rng.vapd_min;
		if (rng.vapd_max && raw > rng.vapd_max)
			raw = rng.vapd_max;
		v.voltage_val = raw;
		if (optic_xio(fd, FIO_CAL_DCDC_APD_VOLTAGE_SET, &v, sizeof(v)) != 0)
			return 1;
		printf("gpon-cal: VAPD target set to %.2f V\n",
		       raw / (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE));
		return 0;
	}
	return 1;
}

static void usage(void)
{
	printf("Usage: gpon-cal <subcommand> [options]\n"
	       "Read-only / safe diagnostics (work with tx_lockout=Y):\n"
	       "  status [--json]             Show GOI/BOSA/DCDC/MM/alarm status\n"
	       "  self-test [--json]          Run non-destructive bench health check\n"
	       "  tables-dump [--table NAME]  Dump GOI optical calibration tables\n"
	       "  measure [--samples N] [--json] Multi-sample averaged measurements\n"
	       "  bert-status [--json]        Read BERT config and error counters\n"
	       "  ddm [--json]                Show SFF-8472 DDM summary\n"
	       "  fuses [--json]              Read factory silicon eFuse trim registers\n"
	       "Active TX/calibration (requires --allow-tx AND tx_lockout=N):\n"
	       "  cal-init | cal-exit | mpd-offset | mpd-gain | mpd-level\n"
	       "  rssi-dark | rssi-offset | bert-start <prbs7|15|23|31> [--loopback]\n"
	       "  bert-stop | bert-sync | tx-dac <bias> <mod> | vapd-set <mv>\n");
}

int gpon_cal_main(int argc, char **argv)
{
	int json = 0, allow_tx = 0, i, fd, rc;
	unsigned int samples = 3;
	const char *table_filter = NULL;
	const char *cmd;

	if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
		usage();
		return argc < 2 ? 1 : 0;
	}
	cmd = argv[1];

	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0)
			json = 1;
		else if (strcmp(argv[i], "--allow-tx") == 0)
			allow_tx = 1;
		else if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc)
			samples = (unsigned int)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--table") == 0 && i + 1 < argc)
			table_filter = argv[++i];
	}

	if (strcmp(cmd, "cal-init") == 0 || strcmp(cmd, "cal-exit") == 0 ||
	    strcmp(cmd, "mpd-offset") == 0 || strcmp(cmd, "mpd-gain") == 0 ||
	    strcmp(cmd, "mpd-level") == 0 || strcmp(cmd, "rssi-dark") == 0 ||
	    strcmp(cmd, "rssi-offset") == 0 || strcmp(cmd, "bert-start") == 0 ||
	    strcmp(cmd, "bert-stop") == 0 || strcmp(cmd, "bert-sync") == 0 ||
	    strcmp(cmd, "tx-dac") == 0 || strcmp(cmd, "vapd-set") == 0) {
		int g = guard_active_tx(allow_tx);
		if (g != 0)
			return g;
		fd = open(optic_dev_path(), O_RDWR);
		if (fd < 0) {
			fprintf(stderr, "gpon-cal: cannot open %s: %s\n",
				optic_dev_path(), strerror(errno));
			return 1;
		}
		rc = cmd_active_op(fd, cmd, argc - 2, argv + 2, allow_tx);
		close(fd);
		return rc;
	}

	fd = open(optic_dev_path(), O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "gpon-cal: cannot open %s: %s\n",
			optic_dev_path(), strerror(errno));
		return 1;
	}

	if (strcmp(cmd, "status") == 0)
		rc = cmd_status(fd, json);
	else if (strcmp(cmd, "self-test") == 0)
		rc = cmd_self_test(fd, json);
	else if (strcmp(cmd, "tables-dump") == 0)
		rc = cmd_tables_dump(fd, table_filter);
	else if (strcmp(cmd, "measure") == 0)
		rc = cmd_measure(fd, samples, json);
	else if (strcmp(cmd, "bert-status") == 0)
		rc = cmd_bert_status(fd, json);
	else if (strcmp(cmd, "ddm") == 0)
		rc = cmd_ddm(fd, json);
	else if (strcmp(cmd, "fuses") == 0)
		rc = cmd_fuses(fd, json);
	else {
		usage();
		rc = 1;
	}

	close(fd);
	return rc;
}

#ifndef GPON_CAL_TEST
int main(int argc, char **argv)
{
	return gpon_cal_main(argc, argv);
}
#endif
