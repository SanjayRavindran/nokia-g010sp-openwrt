/* SPDX-License-Identifier: GPL-2.0-only */
#define GPON_MONIT_TEST 1
#include "../src/gpon_monit.c"

#include <assert.h>

int main(void)
{
	struct monit_cfg c = {
		.interval_s = 5,
		.die_warn_c = 80.0, .die_crit_c = 95.0,
		.bosa_warn_c = 80.0, .bosa_crit_c = 95.0,
		.vapd_min_v = 15.0, .vapd_max_v = 75.0,
		.auto_recover_omcid = 1, .auto_reboot = 0,
		.status_path = "/tmp/test-gpon-monit-status.json",
	};
	struct monit_sample s;
	struct monit_eval e;

	/* 1. Healthy bench state: O1 + fiber_los + tx_lockout=Y MUST be health="ok" */
	memset(&s, 0, sizeof s);
	s.tx_lockout = 1;
	s.optic_ok = 1; s.onu_ok = 1; s.gpe_ok = 1;
	s.omcid_alive = 1; s.sgmii_up = 1;
	s.fiber_los = 1; s.ploam_state = 1;
	s.have_die = 1; s.die_temp_c = 49.0;
	s.have_bosa = 1; s.bosa_temp_c = 66.0;
	s.have_vapd = 1; s.vapd_v = 41.5;
	monit_evaluate(&c, &s, &e);
	assert(strcmp(e.health, "ok") == 0 && e.nfaults == 0);
	assert(monit_write_status(&c, &s, &e, 1, 10) == 0);

	/* 2. Thermal warning */
	s.die_temp_c = 82.0;
	monit_evaluate(&c, &s, &e);
	assert(strcmp(e.health, "warn") == 0 && e.nfaults == 1 && strcmp(e.faults[0], "temp_die_high") == 0);

	/* 3. BOSA overload + omcid down -> critical */
	s.die_temp_c = 49.0;
	s.bosa_overload = 1;
	s.omcid_alive = 0;
	monit_evaluate(&c, &s, &e);
	assert(strcmp(e.health, "critical") == 0 && e.nfaults == 2);

	/* 4. VAPD out of range -> warn */
	s.bosa_overload = 0;
	s.omcid_alive = 1;
	s.vapd_v = 80.0;
	monit_evaluate(&c, &s, &e);
	assert(strcmp(e.health, "warn") == 0 && strcmp(e.faults[0], "vapd_out_of_range") == 0);

	printf("test_monit: ALL PASSED\n");
	return 0;
}
