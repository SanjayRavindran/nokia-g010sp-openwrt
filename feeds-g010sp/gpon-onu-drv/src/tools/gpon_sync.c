/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * gpon-sync: IEEE 1588v2 PTP/ToD 1PPS and ITU-T G.8261/G.8262 SyncE CLI
 * over Lantiq Falcon /dev/onu0 ioctls.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "drv_onu_std_defs.h"
#include "drv_onu_interface.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_lan_interface.h"

#define DEFAULT_ONU_DEV "/dev/onu0"

static int xio(int fd, unsigned long cmd, void *data, uint32_t len)
{
	struct fio_exchange ex;

	ex.error = 0;
	ex.length = len;
	ex.p_data = data;
	if (ioctl(fd, cmd, &ex) < 0 || ex.error != 0)
		return -1;
	return 0;
}

static int count_sys_entries(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *de;
	int n = 0;

	if (!d)
		return 0;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] != '.')
			n++;
	}
	closedir(d);
	return n;
}

static const char *mode_name(uint32_t m)
{
	switch (m) {
	case LAN_SYNCE_OFF: return "off";
	case LAN_SYNCE_AUTO: return "auto";
	case LAN_SYNCE_FORCE_SQUELCH: return "force-squelch";
	default: return "unknown";
	}
}

static void usage(void)
{
	printf("Usage: gpon-sync <subcommand> [options]\n"
	       "  tod-init [--pps-width N] [--delay N]          Init ToD 1PPS interface\n"
	       "  tod-get [--json]                               Read Falcon ToD UTC & PTP/PPS sysfs\n"
	       "  tod-sync-set <multiframe> <sec> <nsec> [--ext S] Arm GTC ToD sync\n"
	       "  tod-sync-get [--json]                          Read last ToD sync target\n"
	       "  synce-status [--json]                          Read ITU-T G.8261 SyncE state\n"
	       "  synce-set <off|auto|force-squelch> [--squelch-on-los 0|1] [--confirm-drop-link]\n");
}

int gpon_sync_main(int argc, char **argv)
{
	const char *cmd, *dev = getenv("GPON_SYNC_DEV");
	int json = 0, confirm = 0, i, fd, rc = 0;

	if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
		usage();
		return argc < 2 ? 1 : 0;
	}
	cmd = argv[1];
	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0)
			json = 1;
		else if (strcmp(argv[i], "--confirm-drop-link") == 0)
			confirm = 1;
	}

	/* Safety interlock before opening device */
	if (strcmp(cmd, "synce-set") == 0 && argc >= 3 &&
	    strcmp(argv[2], "force-squelch") == 0 && !confirm) {
		fprintf(stderr,
			"REFUSED: force-squelch drops SGMII link; pass --confirm-drop-link to override\n");
		return 2;
	}

	fd = open((dev && dev[0]) ? dev : DEFAULT_ONU_DEV, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "gpon-sync: cannot open %s: %s\n",
			(dev && dev[0]) ? dev : DEFAULT_ONU_DEV, strerror(errno));
		return 1;
	}

	if (strcmp(cmd, "tod-init") == 0) {
		struct gpe_tod_init_data d = { .pps_pulse_width = 100, .interrupt_delay = 10 };
		for (i = 2; i + 1 < argc; i++) {
			if (strcmp(argv[i], "--pps-width") == 0)
				d.pps_pulse_width = (uint32_t)strtoul(argv[++i], NULL, 0);
			else if (strcmp(argv[i], "--delay") == 0)
				d.interrupt_delay = (uint32_t)strtoul(argv[++i], NULL, 0);
		}
		if (d.pps_pulse_width > 4095) d.pps_pulse_width = 4095;
		if (d.interrupt_delay > 4095) d.interrupt_delay = 4095;
		if (xio(fd, FIO_GPE_TOD_INIT, &d, sizeof(d)) != 0)
			rc = 1;
		else
			printf("ToD initialized (pps_width=%u*100us delay=%u*100us)\n",
			       d.pps_pulse_width, d.interrupt_delay);
	} else if (strcmp(cmd, "tod-get") == 0) {
		struct gpe_tod t;
		int ptp_n = count_sys_entries("/sys/class/ptp");
		int pps_n = count_sys_entries("/sys/class/pps");
		memset(&t, 0, sizeof(t));
		if (xio(fd, FIO_GPE_TOD_GET, &t, sizeof(t)) != 0) {
			fprintf(stderr, "gpon-sync: FIO_GPE_TOD_GET failed\n");
			rc = 1;
		} else if (json) {
			printf("{\"year\":%u,\"mon\":%u,\"mday\":%u,\"hour\":%u,\"min\":%u,"
			       "\"sec\":%u,\"sec_tai\":%u,\"ptp_devices\":%d,\"pps_devices\":%d}\n",
			       t.year, t.mon, t.mday, t.hour, t.min, t.sec, t.sec_tai, ptp_n, pps_n);
		} else {
			printf("ToD %04u-%02u-%02u %02u:%02u:%02u (tai=%u) ptp=%d pps=%d\n",
			       t.year, t.mon + 1, t.mday, t.hour, t.min, t.sec, t.sec_tai,
			       ptp_n, pps_n);
		}
	} else if (strcmp(cmd, "tod-sync-set") == 0) {
		struct gpe_tod_sync s;
		if (argc < 5) {
			fprintf(stderr, "Usage: gpon-sync tod-sync-set <multiframe> <sec> <nsec> [--ext S]\n");
			rc = 1;
		} else {
			memset(&s, 0, sizeof(s));
			s.multiframe_count = (uint32_t)strtoul(argv[2], NULL, 0);
			s.tod_seconds = (uint32_t)strtoul(argv[3], NULL, 0);
			s.tod_nano_seconds = (uint32_t)strtoul(argv[4], NULL, 0);
			for (i = 5; i + 1 < argc; i++) {
				if (strcmp(argv[i], "--ext") == 0)
					s.tod_extended_seconds = (uint32_t)strtoul(argv[++i], NULL, 0);
			}
			if (xio(fd, FIO_GPE_TOD_SYNC_SET, &s, sizeof(s)) != 0)
				rc = 1;
			else
				printf("ToD sync armed (mf=%u sec=%u nsec=%u)\n",
				       s.multiframe_count, s.tod_seconds, s.tod_nano_seconds);
		}
	} else if (strcmp(cmd, "tod-sync-get") == 0) {
		struct gpe_tod_sync s;
		memset(&s, 0, sizeof(s));
		if (xio(fd, FIO_GPE_TOD_SYNC_GET, &s, sizeof(s)) != 0) {
			rc = 1;
		} else if (json) {
			printf("{\"multiframe\":%u,\"sec\":%u,\"ext_sec\":%u,\"nsec\":%u}\n",
			       s.multiframe_count, s.tod_seconds, s.tod_extended_seconds,
			       s.tod_nano_seconds);
		} else {
			printf("ToD sync target mf=%u sec=%u ext=%u nsec=%u\n",
			       s.multiframe_count, s.tod_seconds, s.tod_extended_seconds,
			       s.tod_nano_seconds);
		}
	} else if (strcmp(cmd, "synce-status") == 0) {
		struct lan_synce_cfg cfg;
		struct lan_synce_status st;
		memset(&cfg, 0, sizeof(cfg));
		memset(&st, 0, sizeof(st));
		if (xio(fd, FIO_LAN_SYNCE_STATUS_GET, &st, sizeof(st)) != 0) {
			rc = 1;
		} else {
			(void)xio(fd, FIO_LAN_SYNCE_CFG_GET, &cfg, sizeof(cfg));
			const char *ssm = st.pon_clock_locked ? "QL-PRC" : "QL-DNU";
			if (json) {
				printf("{\"mode\":\"%s\",\"squelch_on_los\":%s,"
				       "\"tx_amplitude_ok\":%s,\"pon_clock_locked\":%s,"
				       "\"squelched\":%s,\"ssm\":\"%s\"}\n",
				       mode_name(st.mode), cfg.squelch_on_los ? "true" : "false",
				       st.tx_amplitude_ok ? "true" : "false",
				       st.pon_clock_locked ? "true" : "false",
				       st.squelched ? "true" : "false", ssm);
			} else {
				printf("SyncE mode=%s squelch_on_los=%u amp_ok=%u pon_lock=%u squelched=%u ssm=%s\n",
				       mode_name(st.mode), cfg.squelch_on_los,
				       st.tx_amplitude_ok, st.pon_clock_locked, st.squelched, ssm);
			}
		}
	} else if (strcmp(cmd, "synce-set") == 0) {
		struct lan_synce_cfg cfg;
		memset(&cfg, 0, sizeof(cfg));
		if (argc < 3) {
			fprintf(stderr, "Usage: gpon-sync synce-set <off|auto|force-squelch>\n");
			rc = 1;
		} else {
			if (strcmp(argv[2], "off") == 0) cfg.mode = LAN_SYNCE_OFF;
			else if (strcmp(argv[2], "auto") == 0) cfg.mode = LAN_SYNCE_AUTO;
			else if (strcmp(argv[2], "force-squelch") == 0) cfg.mode = LAN_SYNCE_FORCE_SQUELCH;
			else {
				close(fd);
				return 1;
			}
			for (i = 3; i + 1 < argc; i++) {
				if (strcmp(argv[i], "--squelch-on-los") == 0)
					cfg.squelch_on_los = (uint32_t)strtoul(argv[++i], NULL, 0) ? 1u : 0u;
			}
			if (xio(fd, FIO_LAN_SYNCE_CFG_SET, &cfg, sizeof(cfg)) != 0)
				rc = 1;
			else
				printf("SyncE configured mode=%s squelch_on_los=%u\n",
				       mode_name(cfg.mode), cfg.squelch_on_los);
		}
	} else {
		usage();
		rc = 1;
	}

	close(fd);
	return rc;
}

#ifndef GPON_SYNC_TEST
int main(int argc, char **argv)
{
	return gpon_sync_main(argc, argv);
}
#endif
