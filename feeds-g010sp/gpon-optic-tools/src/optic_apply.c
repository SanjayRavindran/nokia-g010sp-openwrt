/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * optic config_apply: reads the GOI configuration from UCI-format files and
 * feeds it to mod_optic through the 4.5.0 optic tool commands (config_goi,
 * config_ranges, ...), in the order of the 4.5.0 /etc/optic/goi_config.sh.
 *
 * The factory firmware did the same in its closed optic binary
 * ("optic config_apply"). Two files are merged, the second one wins:
 *   /etc/config/goi_defaults   board defaults
 *   /etc/config/goi_config     per-unit calibration
 * Keys present in neither file fall back to the generic values of the Lantiq
 * 4.5.0 reference goi_config (built-in table below; none of them is unit
 * calibration). Everything is validated BEFORE the first command is sent.
 *
 * What this does and does not do to the hardware: the config_* commands only
 * store the configuration in the driver and do not enable the laser.
 * `--tables` supplies the driver's worker, which starts GOI automatically
 * after all required tables arrive. `--init` requires a complete table set.
 */
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "optic_apply.h"

#define MAX_KV 512
#define SEC_LEN 32
#define KEY_LEN 48
#define VAL_LEN 96

struct kv {
	char sect[SEC_LEN];
	char key[KEY_LEN];
	char val[VAL_LEN];
};

struct cfgdb {
	struct kv kv[MAX_KV];
	int n;
};

struct builtin {
	const char *sect, *key, *val;
};

/* Generic values of the Lantiq 4.5.0 reference goi_config (public sample).
   Only used for keys the board files do not carry. */
static const struct builtin builtin_defaults[] = {
	{ "global", "LaserAgeStoreCycle", "1200" },
	{ "global", "TempMonitorInterval", "1000" },
	{ "global", "TempMonitorThreshold_MPDcorrection", "3" },
	{ "temperature_tables", "Tref", "300.0" },
	{ "temperature_tables", "VAPD_bd_ref", "43.0" },
	{ "temperature_tables", "VAPD_offset", "3.0" },
	{ "temperature_tables", "VAPD_scal_ref", "0.09" },
	{ "temperature_tables", "VAPD_ext_inductivity", "12" },
	{ "temperature_tables", "VAPD_ext_supply", "3.30" },
	{ "temperature_tables", "VAPD_efficiency", "50" },
	{ "temperature_tables", "VAPD_current_limit", "2.00" },
	{ "temperature_tables", "VAPD_switching_frequency", "976563" },
	{ "temperature_tables", "Tci_Ith_low", "50" },
	{ "temperature_tables", "Tci_Ith_high", "40" },
	{ "temperature_tables", "Tci_SE_low", "-200" },
	{ "temperature_tables", "Tci_SE_high", "-100" },
	{ "temperature_tables", "Tcd_Ith_low", "30" },
	{ "temperature_tables", "Tcd_Ith_high", "30" },
	{ "temperature_tables", "Tcd_SE_low", "30" },
	{ "temperature_tables", "Tcd_SE_high", "30" },
	{ "ranges", "VCore_Min", "0.95" },
	{ "ranges", "VCore_Max", "1.1" },
	{ "ranges", "VDDR_Min", "1.3" },
	{ "ranges", "VDDR_Max", "2.0" },
	{ "ranges", "Overcurrent_Ibias_Thr", "60" },
	{ "ranges", "Overcurrent_Imod_Thr", "60" },
	{ "ranges", "Overcurrent_IbiasImod_Thr", "100" },
	{ "transmitter", "TxEnableDelay", "8" },
	{ "transmitter", "TxDisableDelay", "28" },
	{ "transmitter", "TxFifoSize", "508" },
	{ "transmit_power", "Pth", "6" },
	{ "monitor", "TiaGain_Global", "3" },
	{ "monitor", "MPD_Calibration_Global", "2" },
	{ "monitor", "ImodScalCorr_PL0", "1.0" },
	{ "monitor", "ImodScalCorr_PL1", "1.0" },
	{ "monitor", "ImodScalCorr_PL2", "1.0" },
	{ "monitor", "CoarseFineRatio", "20.00" },
	{ "monitor", "PowerSave", "1" },
	{ "monitor", "CID0_Size", "8" },
	{ "monitor", "CID1_Size", "8" },
	{ "monitor", "CID0_MatchAll", "0" },
	{ "monitor", "CID1_MatchAll", "0" },
	{ "monitor", "CID0_Mask", "0xFFFF" },
	{ "monitor", "CID1_Mask", "0xFFFF" },
	{ "monitor", "rogue_onu_interburst", "0" },
	{ "measurement", "RSSI_autolevel", "0" },
	{ "measurement", "RSSI_1490threshold_low", "40" },
	{ "measurement", "RSSI_1490threshold_high", "70" },
	/* 7.5.1 keys; these values keep the 4.5.0 PN measurement */
	{ "measurement", "Tbosa_source", "0" },
	{ "measurement", "V0K_Tref", "1200" },
	{ "bosa", "UpdateThreshold_Bias", "1" },
	{ "bosa", "UpdateThreshold_Mod", "1" },
	{ "dcdc_core", "R_min", "0.05" },
	{ "dcdc_core", "R_max", "0.15" },
	{ "dcdc_core", "I_min", "1" },
	{ "dcdc_core", "I_max", "4000" },
	{ "dcdc_core", "V_tolerance_input", "5" },
	{ "dcdc_core", "V_tolerance_target", "5" },
	{ "dcdc_core", "pmos_on_delay", "4" },
	{ "dcdc_core", "nmos_on_delay", "7" },
	{ "dcdc_ddr", "R_min", "0.05" },
	{ "dcdc_ddr", "R_max", "0.15" },
	{ "dcdc_ddr", "I_min", "1" },
	{ "dcdc_ddr", "I_max", "4000" },
	{ "dcdc_ddr", "V_tolerance_input", "5" },
	{ "dcdc_ddr", "V_tolerance_target", "5" },
	{ "dcdc_ddr", "pmos_on_delay", "4" },
	{ "dcdc_ddr", "nmos_on_delay", "7" },
	{ NULL, NULL, NULL }
};

/* ---- UCI-format parser ------------------------------------------------- */

static void cfg_set(struct cfgdb *db, const char *sect, const char *key, const char *val)
{
	int i;

	for (i = 0; i < db->n; i++)
		if (!strcmp(db->kv[i].sect, sect) && !strcmp(db->kv[i].key, key))
			break;
	if (i == db->n) {
		if (db->n >= MAX_KV)
			return;
		db->n++;
	}
	snprintf(db->kv[i].sect, SEC_LEN, "%s", sect);
	snprintf(db->kv[i].key, KEY_LEN, "%s", key);
	snprintf(db->kv[i].val, VAL_LEN, "%s", val);
}

/* next token of a line; handles '...' / "..." and a trailing # comment.
   Returns pointer past the token or NULL when the line has no more tokens. */
static const char *next_tok(const char *p, char *out, size_t cap)
{
	size_t n = 0;

	while (*p == ' ' || *p == '\t' || *p == '\r')
		p++;
	if (!*p || *p == '\n' || *p == '#')
		return NULL;
	if (*p == '\'' || *p == '"') {
		char q = *p++;

		while (*p && *p != q && *p != '\n') {
			if (n + 1 < cap)
				out[n++] = *p;
			p++;
		}
		if (*p == q)
			p++;
	} else {
		while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
		       *p != '#') {
			if (n + 1 < cap)
				out[n++] = *p;
			p++;
		}
	}
	out[n] = '\0';
	return p;
}

/* 0 ok, 1 file absent, -1 unreadable */
int optic_cfg_load(struct cfgdb *db, const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512], t0[16], t1[KEY_LEN], t2[VAL_LEN], sect[SEC_LEN] = "";

	if (!f)
		return errno == ENOENT ? 1 : -1;
	while (fgets(line, sizeof line, f)) {
		const char *p = next_tok(line, t0, sizeof t0);

		if (!p)
			continue;
		if (!strcmp(t0, "config")) {
			sect[0] = '\0';
			p = next_tok(p, t1, sizeof t1);	/* type */
			if (!p)
				continue;
			p = next_tok(p, t2, sizeof t2);	/* name */
			{
				const char *nm = p ? t2 : t1;

				if (strlen(nm) < sizeof sect)
					strcpy(sect, nm);
			}
		} else if (!strcmp(t0, "option") && sect[0]) {
			p = next_tok(p, t1, sizeof t1);
			if (!p)
				continue;
			p = next_tok(p, t2, sizeof t2);
			cfg_set(db, sect, t1, p ? t2 : "");
		}
	}
	fclose(f);
	return 0;
}

struct cfgdb *optic_cfg_new(void)
{
	return calloc(1, sizeof(struct cfgdb));
}

/* ---- lookup and argument building ------------------------------------- */

static const char *cfg_find(const struct cfgdb *db, const char *sect, const char *key)
{
	int i;

	for (i = 0; i < db->n; i++)
		if (!strcmp(db->kv[i].sect, sect) && !strcmp(db->kv[i].key, key))
			return db->kv[i].val;
	return NULL;
}

struct argb {
	char buf[2048];
	size_t n;
	int err;
	const struct cfgdb *db;
	char errmsg[160];
};

static void argb_fail(struct argb *a, const char *fmt, ...)
{
	va_list ap;

	if (a->err)
		return;
	a->err = 1;
	va_start(ap, fmt);
	vsnprintf(a->errmsg, sizeof a->errmsg, fmt, ap);
	va_end(ap);
}

static int is_number(const char *s)
{
	char *end = NULL;

	if (!*s)
		return 0;
	errno = 0;
	strtod(s, &end);
	return !errno && end && !*end && end != s;
}

static int is_filename(const char *s)
{
	if (!*s || !strcmp(s, ".") || !strcmp(s, ".."))
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-')
			return 0;
	return 1;
}

static void argb_push(struct argb *a, const char *val)
{
	size_t l = strlen(val);

	if (a->n + l + 2 >= sizeof a->buf) {
		argb_fail(a, "argument list too long");
		return;
	}
	a->buf[a->n++] = ' ';
	memcpy(a->buf + a->n, val, l + 1);
	a->n += l;
}

/* value of `key`, searched in the NULL-terminated list of sections, then in
   the built-in table for the first section */
static const char *lookup(struct argb *a, const char *key, const char *s0, ...)
{
	va_list ap;
	const char *s, *v = NULL;
	int i;

	v = cfg_find(a->db, s0, key);
	va_start(ap, s0);
	while (!v && (s = va_arg(ap, const char *)) != NULL)
		v = cfg_find(a->db, s, key);
	va_end(ap);
	for (i = 0; !v && builtin_defaults[i].sect; i++)
		if (!strcmp(builtin_defaults[i].sect, s0) && !strcmp(builtin_defaults[i].key, key))
			v = builtin_defaults[i].val;
	if (!v)
		argb_fail(a, "missing value %s.%s", s0, key);
	return v;
}

static void num(struct argb *a, const char *key, const char *s0, ...)
{
	va_list ap;
	const char *s, *v;
	const char *alt[4] = { NULL, NULL, NULL, NULL };
	int n = 0;

	va_start(ap, s0);
	while (n < 3 && (s = va_arg(ap, const char *)) != NULL)
		alt[n++] = s;
	va_end(ap);
	v = lookup(a, key, s0, alt[0], alt[1], alt[2], NULL);
	if (!v)
		return;
	if (!is_number(v)) {
		argb_fail(a, "%s.%s is not a number: '%s'", s0, key, v);
		return;
	}
	argb_push(a, v);
}

/* same, but the value may come from another key name (older/newer files) */
static void num_alias(struct argb *a, const char *key, const char *alias, const char *s0)
{
	const char *v = cfg_find(a->db, s0, key);

	if (!v)
		v = cfg_find(a->db, s0, alias);
	if (!v) {
		num(a, key, s0, NULL);
		return;
	}
	if (!is_number(v)) {
		argb_fail(a, "%s.%s is not a number: '%s'", s0, key, v);
		return;
	}
	argb_push(a, v);
}

static void fname(struct argb *a, const char *key)
{
	const char *v = cfg_find(a->db, "temperature_tables", key);

	if (!v || !is_filename(v)) {
		argb_fail(a, "temperature_tables.%s missing or not a plain file name", key);
		return;
	}
	argb_push(a, v);
}

typedef void (*build_fn)(struct argb *a, const char *age_path);

static void build_goi(struct argb *a, const char *age_path)
{
	char age[32] = "0";
	FILE *f;

	num(a, "TempMonitorInterval", "global", NULL);
	num(a, "TempMonitorThreshold_MPDcorrection", "global", NULL);
	num(a, "LaserAgeStoreCycle", "global", NULL);
	f = age_path ? fopen(age_path, "r") : NULL;
	if (f) {
		if (fgets(age, sizeof age, f)) {
			age[strcspn(age, "\r\n")] = '\0';
			if (!is_number(age))
				snprintf(age, sizeof age, "0");
		}
		fclose(f);
	}
	argb_push(a, age);
	num(a, "Polarity_Rx", "global", NULL);
	num(a, "Polarity_Bias", "global", NULL);
	num(a, "Polarity_Mod", "global", NULL);
	num(a, "Temp_IntCorr_AlarmYellow_Set", "global", NULL);
	num(a, "Temp_IntCorr_AlarmYellow_Clear", "global", NULL);
	num(a, "Temp_IntCorr_AlarmRed_Set", "global", NULL);
	num(a, "Temp_IntCorr_AlarmRed_Clear", "global", NULL);
	num(a, "TxEnableDelay", "transmitter", NULL);
	num(a, "TxDisableDelay", "transmitter", NULL);
	num(a, "TxFifoSize", "transmitter", NULL);
	num(a, "Tref", "temperature_tables", NULL);
}

static void build_ranges(struct argb *a, const char *age_path)
{
	static const char *const k[] = {
		"TableTemp_ExtCorr_Min", "TableTemp_ExtCorr_Max",
		"TableTemp_ExtNom_Min", "TableTemp_ExtNom_Max",
		"TableTemp_IntCorr_Min", "TableTemp_IntCorr_Max",
		"TableTemp_IntNom_Min", "TableTemp_IntNom_Max",
		"Ibias_Max", "Imod_Max", "IbiasImod_Max", "CInt_Bias_Max",
		"CInt_Mod_Max", "VAPD_Min", "VAPD_Max", "VCore_Min", "VCore_Max",
		"VDDR_Min", "VDDR_Max", NULL
	};
	int i;

	(void)age_path;
	for (i = 0; k[i]; i++)
		num(a, k[i], "ranges", NULL);
	/* 7.5.x board files keep the APD converter data in dcdc_apd */
	num(a, "VAPD_ext_inductivity", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_ext_supply", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_efficiency", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_current_limit", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_switching_frequency", "temperature_tables", "dcdc_apd", NULL);
	num(a, "Overcurrent_Ibias_Thr", "ranges", NULL);
	num(a, "Overcurrent_Imod_Thr", "ranges", NULL);
	num(a, "Overcurrent_IbiasImod_Thr", "ranges", NULL);
}

static void build_fcsi(struct argb *a, const char *age_path)
{
	(void)age_path;
	num(a, "GVS", "fcsi", NULL);
}

static void build_measure(struct argb *a, const char *age_path)
{
	static const char *const k[] = {
		"Tscal_ref", "pnR", "pnIsource", "RSSI_1490mode",
		"RSSI_1490dark_corr", "RSSI_1490shunt_res", "RSSI_1550vref",
		"RF_1550vref", "RSSI_1490scal_ref", "RSSI_1550scal_ref",
		"RF_1550scal_ref", "RSSI_1490parabolic_ref", "RSSI_1490dark_ref",
		"RSSI_autolevel", "RSSI_1490threshold_low",
		"RSSI_1490threshold_high", "Tbosa_source", "V0K_Tref", NULL
	};
	int i;

	(void)age_path;
	for (i = 0; k[i]; i++)
		num(a, k[i], "measurement", NULL);
}

static void build_mpd(struct argb *a, const char *age_path)
{
	static const char *const k[] = {
		"TiaGain_PL0", "TiaGain_PL1", "TiaGain_PL2", "TiaGain_Global",
		"MPD_Calibration_PL0", "MPD_Calibration_PL1", "MPD_Calibration_PL2",
		"MPD_Calibration_Global", "ImodScalCorr_PL0", "ImodScalCorr_PL1",
		"ImodScalCorr_PL2", "Dcalref0_PL0", "Dcalref1_PL0", "Dcalref0_PL1",
		"Dcalref1_PL1", "Dcalref0_PL2", "Dcalref1_PL2", "Dref0_PL0",
		"Dref1_PL0", "Dref0_PL1", "Dref1_PL1", "Dref0_PL2", "Dref1_PL2",
		"CoarseFineRatio", "PowerSave", "CID0_Size", "CID1_Size",
		"CID0_MatchAll", "CID1_MatchAll", "CID0_Mask", "CID1_Mask",
		"rogue_onu_interburst", NULL
	};
	int i;

	(void)age_path;
	for (i = 0; k[i]; i++)
		num(a, k[i], "monitor", NULL);
}

static void build_omu(struct argb *a, const char *age_path)
{
	static const char *const k[] = {
		"SignalDetectAvailable", "SignalDetectPort", "LolThreshold_set",
		"LolThreshold_clear", "LaserSignalSingleEnded", NULL
	};
	int i;

	(void)age_path;
	for (i = 0; k[i]; i++)
		num(a, k[i], "omu", NULL);
}

static void build_bosa(struct argb *a, const char *age_path)
{
	static const char *const k1[] = {
		"LoopMode", "DeadZoneElimination", "LolThreshold_set",
		"LolThreshold_clear", NULL
	};
	static const char *const k2[] = {
		"RxOverloadThreshold", "CInt_Bias_init", "CInt_Mod_init", "PICtrl",
		"UpdateThreshold_Bias", "UpdateThreshold_Mod",
		"LearningThreshold_Bias", "LearningThreshold_Mod",
		"StableThreshold_Bias", "StableThreshold_Mod",
		"ResetThreshold_Bias", "ResetThreshold_Mod", NULL
	};
	static const char *const k3[] = {
		"P0_0", "P0_1", "P0_2", "P1_0", "P1_1", "P1_2", "Pth", NULL
	};
	int i;

	(void)age_path;
	for (i = 0; k1[i]; i++)
		num(a, k1[i], "bosa", NULL);
	/* 4.5.0 has one LOS threshold; 7.5.x board files carry set/clear. The
	   lower one ("set") is the one kept. */
	num_alias(a, "LosThreshold", "LosThreshold_set", "bosa");
	for (i = 0; k2[i]; i++)
		num(a, k2[i], "bosa", NULL);
	for (i = 0; k3[i]; i++)
		num(a, k3[i], "transmit_power", NULL);
}

static void build_dcdc_apd(struct argb *a, const char *age_path)
{
	(void)age_path;
	num(a, "Rdiv_low", "dcdc_apd", NULL);
	num(a, "Rdiv_high", "dcdc_apd", NULL);
	num(a, "VAPD_ext_supply", "temperature_tables", "dcdc_apd", NULL);
}

static void build_dcdc(struct argb *a, const char *sect)
{
	static const char *const k[] = {
		"R_min", "R_max", "I_min", "I_max", "V_tolerance_input",
		"V_tolerance_target", "pmos_on_delay", "nmos_on_delay", NULL
	};
	int i;

	for (i = 0; k[i]; i++)
		num(a, k[i], sect, NULL);
}

static void build_dcdc_core(struct argb *a, const char *age_path)
{
	(void)age_path;
	build_dcdc(a, "dcdc_core");
}

static void build_dcdc_ddr(struct argb *a, const char *age_path)
{
	(void)age_path;
	build_dcdc(a, "dcdc_ddr");
}

/* ---- tables (explicit step) ------------------------------------------- */

static void tbl_range(struct argb *a, int nominal)
{
	if (nominal) {
		num(a, "TableTemp_ExtNom_Min", "ranges", NULL);
		num(a, "TableTemp_ExtNom_Max", "ranges", NULL);
	} else {
		num(a, "TableTemp_ExtCorr_Min", "ranges", NULL);
		num(a, "TableTemp_ExtCorr_Max", "ranges", NULL);
	}
}

static void build_t_pth(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	fname(a, "Table_Pth_corr");
}

static void build_t_laserref(struct argb *a, const char *x)
{
	static const char *const k[] = {
		"Tci_Ith_low", "Tci_Ith_high", "Tci_SE_low", "Tci_SE_high",
		"Tcd_Ith_low", "Tcd_Ith_high", "Tcd_SE_low", "Tcd_SE_high", NULL
	};
	int i;

	(void)x;
	tbl_range(a, 0);
	for (i = 0; k[i]; i++)
		num(a, k[i], "temperature_tables", NULL);
	fname(a, "Table_LaserRef");
}

static void build_t_ibiasimod(struct argb *a, const char *x)
{
	static const char *const power[] = {
		"P0_0", "P0_1", "P0_2", "P1_0", "P1_1", "P1_2", "Pth", NULL
	};
	static const char *const t[] = {
		"Tci_Ith_low", "Tci_Ith_high", "Tci_SE_low", "Tci_SE_high",
		"Tcd_Ith_low", "Tcd_Ith_high", "Tcd_SE_low", "Tcd_SE_high", NULL
	};
	int i;

	(void)x;
	tbl_range(a, 0);
	for (i = 0; power[i]; i++)
		num(a, power[i], "transmit_power", NULL);
	for (i = 0; t[i]; i++)
		num(a, t[i], "temperature_tables", NULL);
	num(a, "Ibias_Max", "ranges", NULL);
	num(a, "Imod_Max", "ranges", NULL);
	num(a, "IbiasImod_Max", "ranges", NULL);
	fname(a, "Table_Pth_corr");
	fname(a, "Table_LaserRef");
}

static void build_t_vapd(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	num(a, "Tref", "temperature_tables", NULL);
	num(a, "VAPD_bd_ref", "temperature_tables", NULL);
	num(a, "VAPD_offset", "temperature_tables", "dcdc_apd", NULL);
	/* 7.5.x files give a low/high pair; the 4.5.0 tool takes one value */
	num_alias(a, "VAPD_scal_ref", "VAPD_scal_ref_high", "temperature_tables");
	num(a, "VAPD_Min", "ranges", NULL);
	num(a, "VAPD_Max", "ranges", NULL);
	num(a, "VAPD_ext_inductivity", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_ext_supply", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_efficiency", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_current_limit", "temperature_tables", "dcdc_apd", NULL);
	num(a, "VAPD_switching_frequency", "temperature_tables", "dcdc_apd", NULL);
}

static void build_t_mpdresp(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	fname(a, "Table_MPDresp_corr");
}

static void build_t_rssi1490(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	fname(a, "Table_RSSI1490_corr");
}

static void build_t_rssi1550(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	fname(a, "Table_RSSI1550_corr");
}

static void build_t_rf1550(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 0);
	fname(a, "Table_RF1550_corr");
}

static void build_t_temptrans(struct argb *a, const char *x)
{
	(void)x;
	tbl_range(a, 1);
	fname(a, "Table_TempTrans_ext");
}

struct step {
	const char *cmd;
	build_fn build;
	const char *optional_key;
};

/* order of 4.5.0 optic_config_all / optic_read_tables */
static const struct step config_steps[] = {
	{ "config_goi", build_goi, NULL },
	{ "config_ranges", build_ranges, NULL },
	{ "config_fcsi", build_fcsi, NULL },
	{ "config_measure", build_measure, NULL },
	{ "config_mpd", build_mpd, NULL },
	{ "config_omu", build_omu, NULL },
	{ "config_bosa", build_bosa, NULL },
	{ "config_dcdc_apd", build_dcdc_apd, NULL },
	{ "config_dcdc_core", build_dcdc_core, NULL },
	{ "config_dcdc_ddr", build_dcdc_ddr, NULL },
	{ NULL, NULL, NULL }
};

static const struct step table_steps[] = {
	{ "read_table_pth", build_t_pth, "Table_Pth_corr" },
	{ "read_table_laserref", build_t_laserref, NULL },
	{ "read_table_ibiasimod", build_t_ibiasimod, "Table_Pth_corr" },
	{ "read_table_vapd", build_t_vapd, NULL },
	{ "read_table_mpdresp", build_t_mpdresp, "Table_MPDresp_corr" },
	{ "read_table_rssi1490", build_t_rssi1490, "Table_RSSI1490_corr" },
	{ "read_table_rssi1550", build_t_rssi1550, "Table_RSSI1550_corr" },
	{ "read_table_rf1550", build_t_rf1550, "Table_RF1550_corr" },
	{ "read_table_temptrans", build_t_temptrans, "Table_TempTrans_ext" },
	{ NULL, NULL, NULL }
};

/* ---- driver of the whole thing ---------------------------------------- */

struct plan {
	char cmd[32];
	char args[2048];
};

static int plan_steps(const struct cfgdb *db, const struct step *st, const char *age,
		      struct plan *out, int *n, int max)
{
	int i, bad = 0;

	for (i = 0; st[i].cmd; i++) {
		if (st[i].optional_key &&
		    !cfg_find(db, "temperature_tables", st[i].optional_key))
			continue;
		struct argb *a = calloc(1, sizeof *a);

		if (!a)
			return -1;
		a->db = db;
		st[i].build(a, age);
		if (a->err) {
			fprintf(stderr, "optic config_apply: %s: %s\n", st[i].cmd, a->errmsg);
			bad++;
		} else if (*n < max) {
			snprintf(out[*n].cmd, sizeof out[*n].cmd, "%s", st[i].cmd);
			snprintf(out[*n].args, sizeof out[*n].args, "%s", a->buf);
			(*n)++;
		}
		free(a);
	}
	return bad;
}

int optic_config_apply(const struct optic_apply_opts *o, optic_exec_fn exec, void *ctx)
{
	struct cfgdb *db, *ucfg;
	struct plan plan[32];
	int n = 0, bad, i, fail = 0, rc;
	int has_cfg_tscal, has_cfg_v0k;
	const char *defaults = o->defaults ? o->defaults : "/etc/config/goi_defaults";
	const char *config = o->config ? o->config : "/etc/config/goi_config";

	if (o->init != o->tables) {
		fprintf(stderr, "optic config_apply: --tables and --init must be used together; tables start the GOI worker and may enable the laser\n");
		return 1;
	}
	db = optic_cfg_new();
	if (!db)
		return 1;
	rc = optic_cfg_load(db, defaults);
	if (rc < 0) {
		fprintf(stderr, "optic config_apply: cannot read %s\n", defaults);
		free(db);
		return 1;
	}
	if (rc > 0)
		fprintf(stderr, "optic config_apply: %s absent, using the built-in values only\n", defaults);
	ucfg = optic_cfg_new();
	if (!ucfg) {
		free(db);
		return 1;
	}
	rc = optic_cfg_load(ucfg, config);
	if (rc < 0) {
		fprintf(stderr, "optic config_apply: cannot read %s\n", config);
		free(ucfg);
		free(db);
		return 1;
	}
	if (rc > 0)
		fprintf(stderr, "optic config_apply: %s absent\n", config);
	has_cfg_tscal = (cfg_find(ucfg, "measurement", "Tscal_ref") != NULL);
	has_cfg_v0k = (cfg_find(ucfg, "measurement", "V0K_Tref") != NULL);
	for (i = 0; i < ucfg->n; i++)
		cfg_set(db, ucfg->kv[i].sect, ucfg->kv[i].key, ucfg->kv[i].val);
	free(ucfg);
	/* Stock OCAL 6.5.0 goi_config omits V0K_Tref (1200 mV basis), while
	 * goi_defaults sets V0K_Tref=1255. Rescale Tscal_ref with the 321 K pivot
	 * matching Lantiq optic 7.5.1.0 so unmigrated factory blobs don't read +29 C high. */
	if (has_cfg_tscal && !has_cfg_v0k) {
		const char *v0k_s = cfg_find(db, "measurement", "V0K_Tref");
		const char *t_s = cfg_find(db, "measurement", "Tscal_ref");
		double v0k = (v0k_s && is_number(v0k_s)) ? strtod(v0k_s, NULL) : 1200.0;
		double t_old = (t_s && is_number(t_s)) ? strtod(t_s, NULL) : 0.0;

		if (t_old > 0.0 && (v0k < 1199.5 || v0k > 1200.5)) {
			double t_new = (321.0 * t_old) / (321.0 + (v0k - 1200.0) * t_old);
			char buf[32];

			snprintf(buf, sizeof buf, "%.12f", t_new);
			cfg_set(db, "measurement", "Tscal_ref", buf);
		}
	}
	if (o->init) {
		static const char *required[] = {
			"Table_Pth_corr", "Table_LaserRef", "Table_MPDresp_corr",
			"Table_RSSI1490_corr", "Table_RSSI1550_corr",
			"Table_RF1550_corr", "Table_TempTrans_ext", NULL
		};
		for (i = 0; required[i]; i++) {
			if (!cfg_find(db, "temperature_tables", required[i])) {
				fprintf(stderr, "optic config_apply: --init requires %s\n", required[i]);
				free(db);
				return 1;
			}
		}
	}

	bad = plan_steps(db, config_steps, o->age, plan, &n, 32);
	if (o->tables && bad >= 0)
		bad += plan_steps(db, table_steps, NULL, plan, &n, 32);
	free(db);
	if (bad != 0) {
		fprintf(stderr, "optic config_apply: configuration rejected, nothing sent to the driver\n");
		return 1;
	}

	/* BOSA = optic mode 2 (the factory optic.sh does the same for SFP boards) */
	if (exec(ctx, "optic_mode_set", " 2") != 0)
		return 1;
	for (i = 0; i < n; i++) {
		if (exec(ctx, plan[i].cmd, plan[i].args) != 0) {
			fprintf(stderr, "optic config_apply: %s failed\n", plan[i].cmd);
			fail++;
		}
	}
	return fail ? 1 : 0;
}
