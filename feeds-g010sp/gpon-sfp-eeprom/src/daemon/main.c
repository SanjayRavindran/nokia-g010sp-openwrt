/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "monitor.h"
#include "sfp_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
	fprintf(stderr,
		"usage: sfp-eeprom [-a|-n] [-P en|dis] [-c confdir] [-h] [-v]\n"
		"  -a   monitor DDM (default)\n"
		"  -n   program the image and exit\n"
		"  -P   processing flag, en (default) or dis\n"
		"  -c   UCI directory (default /etc/config)\n");
}

static int proc_mode(const char *s, int *on)
{
	if (!strcmp(s, "1") || !strcmp(s, "en") || !strcmp(s, "enable")) {
		*on = 1;
		return 0;
	}
	if (!strcmp(s, "0") || !strcmp(s, "dis") || !strcmp(s, "disable")) {
		*on = 0;
		return 0;
	}
	return -1;
}

int main(int argc, char **argv)
{
	struct sfp_cfg cfg;
	const char *confdir = NULL;
	int do_monitor = 1;
	int proc_on = 1;
	int opt;
	int rc;

	while ((opt = getopt(argc, argv, "ahnvP:c:")) != -1) {
		switch (opt) {
		case 'h':
			usage();
			return 0;
		case 'v':
			printf("sfp-eeprom 1.0\n");
			return 0;
		case 'a':
			do_monitor = 1;
			break;
		case 'n':
			do_monitor = 0;
			break;
		case 'P':
			if (proc_mode(optarg, &proc_on)) {
				usage();
				return 2;
			}
			break;
		case 'c':
			confdir = optarg;
			break;
		default:
			usage();
			return 2;
		}
	}

	sfp_log_open();
	sfp_cfg_init(&cfg);
	sfp_cfg_load(&cfg, confdir);
	if (cfg.ignored)
		sfp_log(LOG_WARNING, "%d invalid UCI field(s) ignored",
			cfg.ignored);
	rc = sfp_service(&cfg, confdir, do_monitor, proc_on);
	sfp_log_close();
	return rc;
}
