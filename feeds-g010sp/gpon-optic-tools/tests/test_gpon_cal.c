#include <sys/ioctl.h>
/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int gpon_cal_main(int argc, char **argv);

static const int FAKE_OPTIC_FD = 420;
static const int FAKE_LOCK_FD = 421;
static char g_lock_val = 'Y';
static unsigned int g_bert_starts = 0;
static unsigned int g_tx_dac_calls = 0;

int __real_open(const char *path, int flags, ...);
int __real_close(int fd);
ssize_t __real_read(int fd, void *buf, size_t count);

int __wrap_open(const char *path, int flags, ...)
{
	mode_t mode = 0;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = (mode_t)va_arg(ap, int);
		va_end(ap);
		return __real_open(path, flags, mode);
	}
	if (strcmp(path, "/dev/optic0") == 0)
		return FAKE_OPTIC_FD;
	if (strcmp(path, "/sys/module/mod_optic/parameters/tx_lockout") == 0)
		return FAKE_LOCK_FD;
	return __real_open(path, flags);
}

int __wrap_close(int fd)
{
	if (fd == FAKE_OPTIC_FD || fd == FAKE_LOCK_FD)
		return 0;
	return __real_close(fd);
}

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
	if (fd == FAKE_LOCK_FD) {
		if (count < 2)
			return 0;
		((char *)buf)[0] = g_lock_val;
		((char *)buf)[1] = '\n';
		return 2;
	}
	return __real_read(fd, buf, count);
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list ap;
	struct optic_exchange *ex;

	if (fd != FAKE_OPTIC_FD) {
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
		s->mode = 1;
		s->rx_enable = true;
		s->tx_enable = false;
		s->loss_of_signal = true;
	} else if (cmd == FIO_GOI_EXT_STATUS_GET) {
		struct optic_ext_status *e = ex->p_data;
		memset(e, 0, sizeof(*e));
		e->pll_lock_status = true;
		e->loss_of_signal = true;
	} else if (cmd == FIO_BOSA_TX_STATUS_GET) {
		struct optic_bosa_tx_status *t = ex->p_data;
		memset(t, 0, sizeof(*t));
	} else if (cmd == FIO_BOSA_ALARM_STATUS_GET) {
		struct optic_bosa_alarm *a = ex->p_data;
		memset(a, 0, sizeof(*a));
		a->loss_of_signal = true;
	} else if (cmd == FIO_DCDC_APD_STATUS_GET) {
		struct optic_dcdc_apd_status *d = ex->p_data;
		memset(d, 0, sizeof(*d));
		d->enable = true;
		d->voltage = (int16_t)(41 * (1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE));
		d->saturation = 88;
	} else if (cmd == FIO_DCDC_CORE_STATUS_GET) {
		struct optic_dcdc_core_status *c = ex->p_data;
		memset(c, 0, sizeof(*c));
		c->enable = true;
		c->voltage = (uint16_t)(1.0 * (1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE));
	} else if (cmd == FIO_DCDC_DDR_STATUS_GET) {
		struct optic_dcdc_ddr_status *d = ex->p_data;
		memset(d, 0, sizeof(*d));
		d->enable = true;
		d->voltage = (uint16_t)(1.5 * (1 << OPTIC_FLOAT2INTSHIFT_VOLTAGE));
	} else if (cmd == FIO_MM_DIE_TEMPERATURE_GET) {
		struct optic_temperature *t = ex->p_data;
		t->temperature = 322; /* ~48.85 C */
	} else if (cmd == FIO_MM_LASER_TEMPERATURE_GET) {
		struct optic_temperature *t = ex->p_data;
		t->temperature = 339; /* ~65.85 C */
	} else if (cmd == FIO_MM_1490_OPTICAL_POWER_GET) {
		struct optic_power *p = ex->p_data;
		p->power_val = 0xffffu;
	} else if (cmd == FIO_BOSA_POWERLEVEL_GET) {
		struct optic_bosa_powerlevel *p = ex->p_data;
		p->powerlevel = OPTIC_POWERLEVEL_0;
	} else if (cmd == FIO_BOSA_LOOPMODE_GET) {
		struct optic_bosa_loopmode *l = ex->p_data;
		l->loop_mode = OPTIC_BOSA_DUALLOOP;
	} else if (cmd == FIO_BERT_STATUS_GET) {
		struct optic_bert_status *b = ex->p_data;
		memset(b, 0, sizeof(*b));
	} else if (cmd == FIO_BERT_CFG_GET) {
		struct optic_bert_cfg *c = ex->p_data;
		memset(c, 0, sizeof(*c));
		c->prbs_type = 7;
	} else if (cmd == FIO_GOI_RANGE_CFG_GET) {
		struct optic_range_config *r = ex->p_data;
		memset(r, 0, sizeof(*r));
		r->ibias_max = 100 << OPTIC_FLOAT2INTSHIFT_CURRENT;
		r->imod_max = 100 << OPTIC_FLOAT2INTSHIFT_CURRENT;
		r->ibiasimod_max = 150 << OPTIC_FLOAT2INTSHIFT_CURRENT;
		r->vapd_min = 20 << OPTIC_FLOAT2INTSHIFT_VOLTAGE;
		r->vapd_max = 70 << OPTIC_FLOAT2INTSHIFT_VOLTAGE;
	} else if (cmd == FIO_GOI_TABLE_GET) {
		union optic_transfer_table_get *t = ex->p_data;
		struct optic_transfer_table_get_in in = t->in;
		if (in.table_type == OPTIC_TABLETYPE_LASERREF &&
		    in.quality == OPTIC_TABLEQUAL_STORE && in.p_data && in.table_depth >= 1) {
			struct optic_tt_laserref *lr = in.p_data;
			memset(lr, 0, sizeof(*lr));
			lr->temp = 306;
			lr->ith = (uint16_t)(5.784 * (1u << OPTIC_FLOAT2INTSHIFT_CURRENT));
			lr->se = (uint16_t)(118.520 * (1u << OPTIC_FLOAT2INTSHIFT_SLOPEEFFICIENCY));
			lr->quality = OPTIC_TABLEQUAL_STORE;
			t->out.table_depth = 1;
		} else {
			t->out.table_depth = 0;
		}
	} else if (cmd == FIO_CAL_FUSES_GET) {
		struct optic_fusing *f = ex->p_data;
		memset(f, 0, sizeof(*f));
		f->format = 1;
		f->vcal_mm20 = 31;
		f->vcal_mm100 = 32;
		f->vcal_mm400 = 33;
		f->rcal_mm = 128;
		f->temp_mm = 30;
		f->tbgp = 4;
		f->vbgp = 3;
		f->irefbgp = 8;
		f->gain_dac_drive = 7;
		f->gain_dac_bias = 9;
		f->offset_dcdc_ddr = 5;
		f->gain_dcdc_ddr = 20;
		f->offset_dcdc_core = -2;
		f->gain_dcdc_core = 25;
		f->offset_dcdc_apd = -3;
		f->gain_dcdc_apd = 30;
	} else if (cmd == FIO_BERT_ENABLE) {
		g_bert_starts++;
	} else if (cmd == FIO_CAL_INIT_BIAS_CURRENT_SET || cmd == FIO_CAL_INIT_MOD_CURRENT_SET) {
		g_tx_dac_calls++;
	}
	return 0;
}

int main(void)
{
	/* Safe read-only commands work under tx_lockout=Y */
	g_lock_val = 'Y';
	char *a1[] = { "gpon-cal", "status", "--json" };
	assert(gpon_cal_main(3, a1) == 0);

	char *a2[] = { "gpon-cal", "self-test", "--json" };
	assert(gpon_cal_main(3, a2) == 0);

	char *a3[] = { "gpon-cal", "measure", "--samples", "3", "--json" };
	assert(gpon_cal_main(5, a3) == 0);

	char *a4[] = { "gpon-cal", "bert-status", "--json" };
	assert(gpon_cal_main(3, a4) == 0);

	char *a5[] = { "gpon-cal", "ddm", "--json" };
	assert(gpon_cal_main(3, a5) == 0);

	char *a6[] = { "gpon-cal", "tables-dump", "laserref" };
	assert(gpon_cal_main(3, a6) == 0);

	char *a7[] = { "gpon-cal", "fuses", "--json" };
	assert(gpon_cal_main(3, a7) == 0);

	char *a8[] = { "gpon-cal", "fuses" };
	assert(gpon_cal_main(2, a8) == 0);

	/* Active TX command MUST fail (rc=2) when tx_lockout=Y even with --allow-tx */
	char *b1[] = { "gpon-cal", "bert-start", "prbs7", "--allow-tx" };
	assert(gpon_cal_main(4, b1) == 2);
	assert(g_bert_starts == 0);

	/* Active TX command MUST fail (rc=2) without --allow-tx even if tx_lockout=N */
	g_lock_val = 'N';
	char *b2[] = { "gpon-cal", "bert-start", "prbs7" };
	assert(gpon_cal_main(3, b2) == 2);
	assert(g_bert_starts == 0);

	/* Active TX succeeds when BOTH tx_lockout=N AND --allow-tx */
	char *b3[] = { "gpon-cal", "bert-start", "prbs15", "--loopback", "--allow-tx" };
	assert(gpon_cal_main(5, b3) == 0);
	assert(g_bert_starts == 1);

	char *b4[] = { "gpon-cal", "tx-dac", "100", "200", "--allow-tx" };
	assert(gpon_cal_main(5, b4) == 0);
	assert(g_tx_dac_calls == 2);

	printf("test_gpon_cal: ALL PASSED\n");
	return 0;
}
