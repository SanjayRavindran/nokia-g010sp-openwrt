/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gpon-monit: Active Falcon BOSA/thermal/DCDC/SGMII/GPE/OMCI fault monitor.
 * Replaces stock monitomcid.sh, monitoptic.sh, and ssb_check.sh cleanly
 * with safe defaults (auto_reboot=0; never modifies tx_lockout or UCI).
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_ploam_interface.h"
#include "drv_onu_lan_interface.h"
#include "drv_onu_gpe_interface.h"

#include "drv_optic_std_defs.h"
#include "drv_optic_interface.h"
#include "drv_optic_goi_interface.h"
#include "drv_optic_bosa_interface.h"
#include "drv_optic_mm_interface.h"
#include "drv_optic_dcdc_apd_interface.h"

#define MONIT_DIR "/var/run/gpon-monit"
#define MONIT_STATUS_PATH "/var/run/gpon-monit/status.json"

struct monit_cfg {
	unsigned interval_s;
	double die_warn_c, die_crit_c;
	double bosa_warn_c, bosa_crit_c;
	double vapd_min_v, vapd_max_v;
	int auto_recover_omcid;
	int auto_reboot;
	const char *status_path;
};

struct monit_sample {
	int tx_lockout;
	int optic_ok, onu_ok, gpe_ok, omcid_alive, sgmii_up;
	int fiber_los;
	int bosa_overload, bosa_tx_fault;
	int ploam_state;
	double die_temp_c, bosa_temp_c, vapd_v;
	int have_die, have_bosa, have_vapd;
};

struct monit_eval {
	const char *health; /* "ok" | "warn" | "critical" */
	const char *faults[12];
	unsigned nfaults;
};

#ifndef GPON_MONIT_TEST
static volatile sig_atomic_t g_stop;

static void on_sig(int s)
{
	(void)s;
	g_stop = 1;
}

static int onu_xio(int fd, unsigned long cmd, void *p, uint32_t len)
{
	struct fio_exchange ex = { 0, len, p };
	return (ioctl(fd, cmd, &ex) == 0 && ex.error == 0) ? 0 : -1;
}

static int optic_xio(int fd, unsigned long cmd, void *p, uint32_t len)
{
	struct optic_exchange ex = { 0, len, p };
	return (ioctl(fd, cmd, &ex) == 0 && ex.error == 0) ? 0 : -1;
}

static int check_omcid_alive(void)
{
	DIR *d = opendir("/proc");
	struct dirent *de;
	int alive = 0;

	if (!d)
		return 0;
	while ((de = readdir(d)) != NULL) {
		char p[280], comm[64] = {0};
		FILE *f;
		if (!isdigit((unsigned char)de->d_name[0]))
			continue;
		snprintf(p, sizeof p, "/proc/%s/comm", de->d_name);
		f = fopen(p, "r");
		if (f) {
			if (fgets(comm, sizeof comm, f) &&
			    strncmp(comm, "omcid-libre", 11) == 0)
				alive = 1;
			fclose(f);
			if (alive)
				break;
		}
	}
	closedir(d);
	return alive;
}

static int read_tx_lockout(void)
{
	char b[8] = {0};
	int fd = open("/sys/module/mod_optic/parameters/tx_lockout", O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return -1;
	return (b[0] == 'Y' || b[0] == 'y' || b[0] == '1') ? 1 : 0;
}

static void collect_sample(struct monit_sample *s)
{
	int fd;

	memset(s, 0, sizeof *s);
	s->tx_lockout = read_tx_lockout();
	s->omcid_alive = check_omcid_alive();

	fd = open("/dev/optic0", O_RDWR);
	if (fd >= 0) {
		struct optic_status ost;
		struct optic_bosa_alarm alm;
		struct optic_temperature dt, bt;
		struct optic_dcdc_apd_status apd;
		double vshift = (double)(1u << OPTIC_FLOAT2INTSHIFT_VOLTAGE);

		s->optic_ok = 1;
		memset(&ost, 0, sizeof ost);
		memset(&alm, 0, sizeof alm);
		if (optic_xio(fd, FIO_GOI_STATUS_GET, &ost, sizeof ost) == 0 && ost.loss_of_signal)
			s->fiber_los = 1;
		if (optic_xio(fd, FIO_BOSA_ALARM_STATUS_GET, &alm, sizeof alm) == 0) {
			if (alm.loss_of_signal)
				s->fiber_los = 1;
			if (alm.rx_overload || alm.bias_overload ||
			    alm.modulation_overload || alm.laser_overload)
				s->bosa_overload = 1;
			if (alm.rogue_p0 || alm.rogue_p1)
				s->bosa_tx_fault = 1;
		}
		if (optic_xio(fd, FIO_MM_DIE_TEMPERATURE_GET, &dt, sizeof dt) == 0 &&
		    dt.temperature != 0xffffu) {
			s->have_die = 1;
			s->die_temp_c = (double)dt.temperature - 273.15;
		}
		if (optic_xio(fd, FIO_MM_LASER_TEMPERATURE_GET, &bt, sizeof bt) == 0 &&
		    bt.temperature != 0xffffu) {
			s->have_bosa = 1;
			s->bosa_temp_c = (double)bt.temperature - 273.15;
		}
		if (optic_xio(fd, FIO_DCDC_APD_STATUS_GET, &apd, sizeof apd) == 0) {
			s->have_vapd = 1;
			s->vapd_v = apd.voltage / vshift;
		}
		close(fd);
	}

	fd = open("/dev/onu0", O_RDWR);
	if (fd >= 0) {
		struct ploam_state_data_get ps;
		union lan_port_status_get_u ls;
		struct gpe_capability cap;

		s->onu_ok = 1;
		memset(&ps, 0, sizeof ps);
		if (onu_xio(fd, FIO_PLOAM_STATE_GET, &ps, sizeof ps) == 0)
			s->ploam_state = (int)ps.curr_state;
		memset(&ls, 0, sizeof ls);
		ls.in.index = 3;
		if (onu_xio(fd, FIO_LAN_PORT_STATUS_GET, &ls, sizeof ls) == 0 &&
		    (ls.out.link_status == LAN_PHY_STATUS_10_UP ||
		     ls.out.link_status == LAN_PHY_STATUS_100_UP ||
		     ls.out.link_status == LAN_PHY_STATUS_1000_UP ||
		     ls.out.link_status == LAN_PHY_STATUS_2500_UP))
			s->sgmii_up = 1;
		memset(&cap, 0, sizeof cap);
		if (onu_xio(fd, FIO_GPE_CAPABILITY_GET, &cap, sizeof cap) == 0)
			s->gpe_ok = 1;
		close(fd);
	}
}
#endif

static void add_fault(struct monit_eval *e, const char *name, int is_crit)
{
	if (e->nfaults < 12)
		e->faults[e->nfaults++] = name;
	if (is_crit)
		e->health = "critical";
	else if (strcmp(e->health, "ok") == 0)
		e->health = "warn";
}

void monit_evaluate(const struct monit_cfg *c, const struct monit_sample *s, struct monit_eval *e)
{
	memset(e, 0, sizeof *e);
	e->health = "ok";

	if (!s->optic_ok || !s->onu_ok || !s->gpe_ok)
		add_fault(e, "gpe_probe_failed", 1);
	if (!s->omcid_alive)
		add_fault(e, "omcid_down", 1);
	if (!s->sgmii_up)
		add_fault(e, "sgmii_link_down", 1);
	if (s->bosa_overload)
		add_fault(e, "bosa_overload", 1);
	if (s->bosa_tx_fault)
		add_fault(e, "bosa_tx_fault", 1);
	if (s->have_die) {
		if (s->die_temp_c >= c->die_crit_c)
			add_fault(e, "temp_die_high", 1);
		else if (s->die_temp_c >= c->die_warn_c)
			add_fault(e, "temp_die_high", 0);
	}
	if (s->have_bosa) {
		if (s->bosa_temp_c >= c->bosa_crit_c)
			add_fault(e, "temp_bosa_high", 1);
		else if (s->bosa_temp_c >= c->bosa_warn_c)
			add_fault(e, "temp_bosa_high", 0);
	}
	if (s->have_vapd && (s->vapd_v < c->vapd_min_v || s->vapd_v > c->vapd_max_v))
		add_fault(e, "vapd_out_of_range", 0);
}

int monit_write_status(const struct monit_cfg *c, const struct monit_sample *s,
		       const struct monit_eval *e, uint64_t polls, uint64_t uptime_s)
{
	const char *path = c->status_path ? c->status_path : MONIT_STATUS_PATH;
	char tmp[160];
	FILE *f;
	unsigned i;

	(void)mkdir(MONIT_DIR, 0755);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "{\"health\":\"%s\",\"uptime_s\":%llu,\"polls\":%llu,\"tx_lockout\":%s,"
		"\"fiber_los\":%s,\"die_temp_c\":%.1f,\"bosa_temp_c\":%.1f,\"vapd_v\":%.2f,"
		"\"ploam\":\"O%d\",\"sgmii_up\":%s,\"omcid_alive\":%s,\"gpe_ok\":%s,"
		"\"bosa_alarms\":{\"overload\":%s,\"tx_fault\":%s},"
		"\"auto_reboot\":%s,\"faults\":[",
		e->health, (unsigned long long)uptime_s, (unsigned long long)polls,
		s->tx_lockout == 1 ? "true" : "false",
		s->fiber_los ? "true" : "false",
		s->have_die ? s->die_temp_c : -273.15,
		s->have_bosa ? s->bosa_temp_c : -273.15,
		s->have_vapd ? s->vapd_v : 0.0,
		s->ploam_state,
		s->sgmii_up ? "true" : "false",
		s->omcid_alive ? "true" : "false",
		s->gpe_ok ? "true" : "false",
		s->bosa_overload ? "true" : "false",
		s->bosa_tx_fault ? "true" : "false",
		c->auto_reboot ? "true" : "false");
	for (i = 0; i < e->nfaults; i++)
		fprintf(f, "%s\"%s\"", i ? "," : "", e->faults[i]);
	fprintf(f, "]}\n");
	fclose(f);
	return rename(tmp, path);
}

#ifndef GPON_MONIT_TEST
int main(int argc, char **argv)
{
	struct monit_cfg cfg = {
		.interval_s = 5,
		.die_warn_c = 80.0, .die_crit_c = 95.0,
		.bosa_warn_c = 85.0, .bosa_crit_c = 95.0,
		.vapd_min_v = 15.0, .vapd_max_v = 75.0,
		.auto_recover_omcid = 1,
		.auto_reboot = 0,
		.status_path = MONIT_STATUS_PATH,
	};
	int i;
	uint64_t polls = 0;
	struct timespec t0, now;
	char prev_health[16] = "init";
	unsigned omcid_down_streak = 0;
	unsigned crit_streak = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc)
			cfg.interval_s = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--die-warn") == 0 && i + 1 < argc)
			cfg.die_warn_c = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--die-crit") == 0 && i + 1 < argc)
			cfg.die_crit_c = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--bosa-warn") == 0 && i + 1 < argc)
			cfg.bosa_warn_c = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--bosa-crit") == 0 && i + 1 < argc)
			cfg.bosa_crit_c = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--vapd-min") == 0 && i + 1 < argc)
			cfg.vapd_min_v = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--vapd-max") == 0 && i + 1 < argc)
			cfg.vapd_max_v = strtod(argv[++i], NULL);
		else if (strcmp(argv[i], "--auto-recover-omcid") == 0)
			cfg.auto_recover_omcid = 1;
		else if (strcmp(argv[i], "--auto-reboot") == 0)
			cfg.auto_reboot = 1;
	}
	if (cfg.interval_s < 1)
		cfg.interval_s = 1;

	openlog("gpon-monit", LOG_PID, LOG_DAEMON);
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);
	clock_gettime(CLOCK_MONOTONIC, &t0);

	while (!g_stop) {
		struct monit_sample s;
		struct monit_eval e;

		collect_sample(&s);
		monit_evaluate(&cfg, &s, &e);
		polls++;
		clock_gettime(CLOCK_MONOTONIC, &now);
		(void)monit_write_status(&cfg, &s, &e, polls, (uint64_t)(now.tv_sec - t0.tv_sec));

		if (strcmp(prev_health, e.health) != 0) {
			syslog(strcmp(e.health, "ok") == 0 ? LOG_INFO : LOG_WARNING,
			       "health %s -> %s (faults=%u, tx_lockout=%d)",
			       prev_health, e.health, e.nfaults, s.tx_lockout);
			snprintf(prev_health, sizeof prev_health, "%s", e.health);
		}
		if (!s.omcid_alive && cfg.auto_recover_omcid) {
			omcid_down_streak++;
			if (omcid_down_streak == 2) {
				syslog(LOG_ERR, "omcid-libre missing; invoking /etc/init.d/omcid start");
				(void)system("/etc/init.d/omcid start >/dev/null 2>&1");
			}
		} else {
			omcid_down_streak = 0;
		}
		if (cfg.auto_reboot && strcmp(e.health, "critical") == 0) {
			crit_streak++;
			if (crit_streak >= 12) {
				syslog(LOG_EMERG, "persistent critical fault (%us); rebooting",
				       crit_streak * cfg.interval_s);
				(void)system("reboot >/dev/null 2>&1");
				break;
			}
		} else {
			crit_streak = 0;
		}
		sleep(cfg.interval_s);
	}

	closelog();
	return 0;
}
#endif
