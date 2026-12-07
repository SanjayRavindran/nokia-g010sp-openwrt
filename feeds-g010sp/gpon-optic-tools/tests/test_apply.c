/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Host test for optic config_apply: UCI parsing, merge order, aliases, built-in
 * fallbacks and "validate everything before sending anything". Synthetic
 * values only. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "optic_apply.h"

static char log_[64][2200];
static int nlog;

static int rec(void *ctx, const char *cmd, const char *args)
{
	(void)ctx;
	assert(nlog < 64);
	snprintf(log_[nlog++], sizeof log_[0], "%s%s", cmd, args);
	return 0;
}

static char *tmpfile_with(const char *text)
{
	char *path = strdup("/tmp/optic-test-XXXXXX");
	int fd = mkstemp(path);
	FILE *f;

	assert(fd >= 0);
	f = fdopen(fd, "w");
	fputs(text, f);
	fclose(f);
	return path;
}

static const char *find(const char *cmd)
{
	int i;
	size_t n = strlen(cmd);

	for (i = 0; i < nlog; i++)
		if (!strncmp(log_[i], cmd, n) && (log_[i][n] == ' ' || !log_[i][n]))
			return log_[i];
	return NULL;
}

static const char *defaults_txt =
"config goi global                # comment\n"
"	option TempMonitorInterval \"1000\" # trailing\n"
"	option TempMonitorThreshold_MPDcorrection '3'\n"
"	option LaserAgeStoreCycle 43200\n"
"	option Polarity_Rx '0'\n"
"	option Polarity_Bias '1'\n"
"	option Polarity_Mod '1'\n"
"	option Temp_IntCorr_AlarmYellow_Set '390'\n"
"	option Temp_IntCorr_AlarmYellow_Clear '370'\n"
"	option Temp_IntCorr_AlarmRed_Set '420'\n"
"	option Temp_IntCorr_AlarmRed_Clear '400'\n"
"config goi ranges\n"
"	option TableTemp_ExtCorr_Min '223'\n	option TableTemp_ExtCorr_Max '423'\n"
"	option TableTemp_ExtNom_Min '200'\n	option TableTemp_ExtNom_Max '450'\n"
"	option TableTemp_IntCorr_Min '223'\n	option TableTemp_IntCorr_Max '473'\n"
"	option TableTemp_IntNom_Min '200'\n	option TableTemp_IntNom_Max '450'\n"
"	option Ibias_Max '60'\n	option Imod_Max '80'\n	option IbiasImod_Max '120'\n"
"	option CInt_Bias_Max '7'\n	option CInt_Mod_Max '7'\n"
"	option VAPD_Min '33'\n	option VAPD_Max '55'\n"
"config goi dcdc_apd\n"
"	option Rdiv_low '10000'\n	option Rdiv_high '294000'\n"
"	option VAPD_ext_inductivity '12'\n	option VAPD_ext_supply '3.30'\n"
"	option VAPD_efficiency '50'\n	option VAPD_current_limit '2.00'\n"
"config goi transmitter\n	option TxEnableDelay '8'\n"
"config goi fcsi\n	option GVS '0xF653'\n"
"config goi measurement\n"
"	option Tscal_ref '0.468'\n	option pnR '1.0'\n	option pnIsource '1'\n"
"	option Tbosa_source '1'\n	option V0K_Tref '1255'\n"
"	option RSSI_1490mode '1'\n	option RSSI_1490dark_corr '1.20'\n"
"	option RSSI_1490shunt_res '4990'\n	option RSSI_1550vref '1'\n"
"	option RF_1550vref '1'\n	option RSSI_1490scal_ref '0.07'\n"
"	option RSSI_1550scal_ref '0.10'\n	option RF_1550scal_ref '0.10'\n"
"	option RSSI_1490parabolic_ref '0.08'\n	option RSSI_1490dark_ref '0.002'\n"
"config goi monitor\n"
"	option TiaGain_PL0 '2'\n	option TiaGain_PL1 '3'\n	option TiaGain_PL2 '3'\n"
"	option MPD_Calibration_PL0 '3'\n	option MPD_Calibration_PL1 '2'\n	option MPD_Calibration_PL2 '2'\n"
"	option Dcalref0_PL0 '1'\n	option Dcalref1_PL0 '2'\n	option Dcalref0_PL1 '3'\n"
"	option Dcalref1_PL1 '4'\n	option Dcalref0_PL2 '5'\n	option Dcalref1_PL2 '6'\n"
"	option Dref0_PL0 '7'\n	option Dref1_PL0 '8'\n	option Dref0_PL1 '9'\n"
"	option Dref1_PL1 '10'\n	option Dref0_PL2 '11'\n	option Dref1_PL2 '12'\n"
"config goi omu\n	option SignalDetectAvailable '1'\n	option SignalDetectPort '2'\n"
"	option LolThreshold_set '20'\n	option LolThreshold_clear '20'\n	option LaserSignalSingleEnded '1'\n"
"config goi bosa\n"
"	option LoopMode '2'\n	option DeadZoneElimination '0'\n"
"	option LolThreshold_set '20'\n	option LolThreshold_clear '21'\n"
"	option LosThreshold_set '0.0005'\n	option LosThreshold_clear '0.0010'\n"
"	option RxOverloadThreshold '0.2000'\n	option CInt_Bias_init '2'\n	option CInt_Mod_init '2'\n"
"	option PICtrl '0x00004049'\n"
"	option LearningThreshold_Bias '99'\n	option LearningThreshold_Mod '99'\n"
"	option StableThreshold_Bias '2'\n	option StableThreshold_Mod '2'\n"
"	option ResetThreshold_Bias '70'\n	option ResetThreshold_Mod '70'\n"
"config goi transmit_power\n"
"	option P0_0 '180'\n	option P1_0 '3820'\n	option P0_1 '90'\n	option P1_1 '1910'\n"
"	option P0_2 '45'\n	option P1_2 '955'\n"
"config goi dcdc_core\n	option R_min '0.06'\n";

static const char *override_txt =
"config goi 'monitor'\n	option TiaGain_PL0 '1'\n	option Dref1_PL2 '99'\n"
"config goi 'bosa'\n	option LoopMode '1'\n";

int main(void)
{
	char *d = tmpfile_with(defaults_txt), *c = tmpfile_with(override_txt);
	char *bad = tmpfile_with("config goi 'monitor'\n	option Dref1_PL2 'abc'\n");
	char *none = strdup("/nonexistent/goi");
	struct optic_apply_opts o = { d, c, "/nonexistent/age", 0, 0 };
	const char *s;

	/* nominal run */
	assert(optic_config_apply(&o, rec, NULL) == 0);
	assert(nlog == 11);
	assert(!strcmp(log_[0], "optic_mode_set 2"));
	s = find("config_goi");
	assert(s && !strcmp(s, "config_goi 1000 3 43200 0 0 1 1 390 370 420 400 8 28 508 300.0"));
	s = find("config_ranges");
	/* APD converter data come from dcdc_apd (7.5.x layout), VCore/VDDR from the built-ins */
	assert(s && strstr(s, "33 55 0.95 1.1 1.3 2.0 12 3.30 50 2.00 976563 60 60 100"));
	assert(find("config_fcsi") && strstr(find("config_fcsi"), " 0xF653"));
	/* 7.5.1 PN measurement of the MA5671A: Tbosa_source, V0K_Tref at the end */
	s = find("config_measure");
	assert(s && strstr(s, " 1 1255") && s[strlen(s) - 1] == '5');
	s = find("config_mpd");
	/* second file wins (TiaGain_PL0 1, Dref1_PL2 99), built-in for TiaGain_Global */
	assert(s && strstr(s, "config_mpd 1 3 3 3 3 2 2 2 "));
	assert(strstr(s, " 11 99 20.00 1 8 8 0 0 0xFFFF 0xFFFF 0"));
	s = find("config_bosa");
	/* open loop from the override; LOS threshold taken from the *_set key */
	assert(s && !strncmp(s, "config_bosa 1 0 20 21 0.0005 0.2000 2 2 0x00004049 1 1 99 99 2 2 70 70 180 90 45 3820 1910 955 6", 40));
	assert(strstr(s, "0.0005 0.2000"));
	assert(strstr(s, " 180 90 45 3820 1910 955 6"));
	s = find("config_dcdc_core");
	assert(s && !strcmp(s, "config_dcdc_core 0.06 0.15 1 4000 5 5 4 7"));
	assert(!find("goi_init"));

	/* invalid number: nothing at all reaches the driver */
	nlog = 0;
	o.config = bad;
	assert(optic_config_apply(&o, rec, NULL) == 1);
	assert(nlog == 0);

	/* missing defaults file and no data: the built-ins are not enough */
	nlog = 0;
	o.defaults = none;
	o.config = none;
	assert(optic_config_apply(&o, rec, NULL) == 1);
	assert(nlog == 0);

	/* tables are an explicit step and need file names */
	nlog = 0;
	o.defaults = d;
	o.config = c;
	o.tables = 1;
	o.init = 1;
	assert(optic_config_apply(&o, rec, NULL) == 1);
	assert(nlog == 0);

	/* The driver cannot leave CONFIG until every internal table is set. */
	{
		char *unit = tmpfile_with(
			"config goi temperature_tables\n"
			"\toption Table_Pth_corr 'pth.csv'\n"
			"\toption Table_LaserRef 'laser.csv'\n"
			"\toption Table_RSSI1490_corr 'rssi.csv'\n"
			"\toption Table_TempTrans_ext 'temp.csv'\n");
		o.config = unit;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 1 && nlog == 0);
		unlink(unit);
		free(unit);
	}
	{
		char *unit = tmpfile_with(
			"config goi temperature_tables\n"
			"\toption Table_Pth_corr 'pth.csv'\n"
			"\toption Table_LaserRef 'laser.csv'\n"
			"\toption Table_MPDresp_corr 'mpd.csv'\n"
			"\toption Table_RSSI1490_corr 'rssi.csv'\n"
			"\toption Table_RSSI1550_corr 'rssi1550.csv'\n"
			"\toption Table_RF1550_corr 'rf1550.csv'\n"
			"\toption Table_TempTrans_ext 'temp.csv'\n"
			"\toption VAPD_bd_ref '40.000'\n"
			"\toption VAPD_scal_ref_high '0.050'\n");
		o.config = unit;
		o.init = 0;
		nlog = 0;
		/* Tables alone would make the driver worker reach RUN and enable ENPD. */
		assert(optic_config_apply(&o, rec, NULL) == 1);
		assert(nlog == 0);
		o.init = 1;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 0);
		assert(nlog == 20);
		assert(!strcmp(log_[11], "read_table_pth 223 423 pth.csv"));
		assert(!strcmp(log_[12], "read_table_laserref 223 423 50 40 -200 -100 30 30 30 30 laser.csv"));
		assert(!strncmp(log_[13], "read_table_ibiasimod 223 423 180 90 45 3820 1910 955 6 ",
			strlen("read_table_ibiasimod 223 423 180 90 45 3820 1910 955 6 ")));
		assert(strstr(log_[13], " pth.csv laser.csv"));
		assert(strstr(log_[14], " 300.0 40.000 3.0 0.050 33 55 "));
		assert(!strcmp(log_[15], "read_table_mpdresp 223 423 mpd.csv"));
		assert(!strcmp(log_[16], "read_table_rssi1490 223 423 rssi.csv"));
		assert(!strcmp(log_[17], "read_table_rssi1550 223 423 rssi1550.csv"));
		assert(!strcmp(log_[18], "read_table_rf1550 223 423 rf1550.csv"));
		assert(!strcmp(log_[19], "read_table_temptrans 200 450 temp.csv"));
		o.init = 1;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 0);
		assert(nlog == 20 && !find("goi_init"));
		o.tables = 0;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 1 && nlog == 0);
		o.tables = 1;
		o.config = c;
		assert(optic_config_apply(&o, rec, NULL) == 1 && nlog == 0);
		unlink(unit);
		free(unit);
	}

	/* Auto-migration of OCAL 6.5.0 Tscal_ref (1200 mV basis -> 1255 mV basis) */
	o.tables = 0;
	o.init = 0;
	{
		char *unmigrated = tmpfile_with(
			"config goi 'measurement'\n"
			"\toption Tscal_ref '0.528096795082'\n");
		o.config = unmigrated;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 0);
		s = find("config_measure");
		assert(s && !strncmp(s, "config_measure 0.484277491312 ", 30));
		unlink(unmigrated);
		free(unmigrated);
	}
	{
		char *migrated = tmpfile_with(
			"config goi 'measurement'\n"
			"\toption V0K_Tref '1255'\n"
			"\toption Tscal_ref '0.484277491312'\n");
		o.config = migrated;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 0);
		s = find("config_measure");
		assert(s && !strncmp(s, "config_measure 0.484277491312 ", 30));
		unlink(migrated);
		free(migrated);
	}
	{
		char *no_tscal = tmpfile_with("config goi 'monitor'\n\toption TiaGain_PL0 '2'\n");
		o.config = no_tscal;
		nlog = 0;
		assert(optic_config_apply(&o, rec, NULL) == 0);
		s = find("config_measure");
		assert(s && !strncmp(s, "config_measure 0.468 ", 21));
		unlink(no_tscal);
		free(no_tscal);
	}

	unlink(d);
	unlink(c);
	unlink(bad);
	free(d);
	free(c);
	free(bad);
	free(none);
	puts("test_apply: ok");
	return 0;
}
