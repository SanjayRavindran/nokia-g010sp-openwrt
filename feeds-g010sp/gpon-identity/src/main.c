/* SPDX-License-Identifier: GPL-2.0-only */
#include "identity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

/* F4: the GPON_IDENTITY_* path overrides are test seams. Production builds
 * (no -DGPON_IDENTITY_TESTING) never read them from the environment, so a
 * controlled environment cannot redirect the root-owned identity file. */
#ifdef GPON_IDENTITY_TESTING
#define ID_GETENV(n) getenv(n)
#else
#define ID_GETENV(n) ((char *)NULL)
#endif

#define ID_FILE_DEFAULT "/var/run/gpon/identity"
#define ID_BODY_MAX 4096
#define ID_SIDE_MAX 8192

static void usage(void)
{
	fprintf(stderr,
		"usage: gpon-identity [--reload | --json | --mac-lines]\n"
		"  (default and --reload) write %s mode 0600\n"
		"  --json       print effective identity; secrets masked\n"
		"  --mac-lines  print host=/lct0= only for valid UCI MAC overrides\n",
		ID_FILE_DEFAULT);
}

static char *read_capped(FILE *fp, size_t cap, int *truncated)
{
	char *buf;
	size_t n = 0;
	size_t got;

	*truncated = 0;
	buf = calloc(1, cap);
	if (!buf)
		return NULL;
	while (n + 1 < cap) {
		got = fread(buf + n, 1, cap - 1 - n, fp);
		n += got;
		if (got == 0)
			break;
	}
	buf[n] = '\0';
	if (!feof(fp))
		*truncated = 1;
	return buf;
}

static char *read_path(const char *path, size_t cap, int *truncated)
{
	FILE *fp;
	char *buf;

	*truncated = 0;
	fp = fopen(path, "r");
	if (!fp)
		return NULL;
	buf = read_capped(fp, cap, truncated);
	fclose(fp);
	return buf;
}

static int load_side(const char *env_name, const char *default_path,
		     int fixture_mode, char **out)
{
	const char *path;
	int truncated = 0;
	const char *label;

	*out = NULL;
	path = ID_GETENV(env_name);
	label = env_name;
	if (path && path[0]) {
		*out = read_path(path, ID_SIDE_MAX, &truncated);
		if (!*out) {
			id_log(LOG_WARNING, "cannot read %s", env_name);
			*out = calloc(1, 1);
		}
	} else if (!fixture_mode && default_path) {
		label = default_path;
		*out = read_path(default_path, ID_SIDE_MAX, &truncated);
		if (!*out)
			*out = calloc(1, 1);
	} else {
		*out = calloc(1, 1);
	}
	if (!*out)
		return -1;
	if (truncated)
		id_log(LOG_WARNING, "truncating %s", label);
	return 0;
}

static int load_identity(struct gpon_id *id, int require_factory)
{
	const char *factory_path;
	const char *uci_path;
	char *mtd = NULL;
	char *cmdline = NULL;
	FILE *fp = NULL;
	int fixture;
	int rc = 0;
	int factory_ok = 0;

	factory_path = ID_GETENV("GPON_IDENTITY_FACTORY");
	uci_path = ID_GETENV("GPON_IDENTITY_UCI");
	fixture = factory_path && factory_path[0];

	if (load_side("GPON_IDENTITY_MTD", fixture ? NULL : "/proc/mtd",
		      fixture, &mtd) != 0 ||
	    load_side("GPON_IDENTITY_CMDLINE", fixture ? NULL : "/proc/cmdline",
		      fixture, &cmdline) != 0) {
		rc = -1;
		goto out;
	}

	if (fixture) {
		fp = fopen(factory_path, "r");
		if (!fp)
			id_log(LOG_WARNING, "cannot read GPON_IDENTITY_FACTORY");
		if (fp && id_load_factory_stream(id, fp, mtd, cmdline) == 0)
			factory_ok = 1;
		if (fp) {
			if (fclose(fp) != 0)
				factory_ok = 0;
			fp = NULL;
		}
	} else {
		if (access("/var/run/gpon/fw_env_factory.config", R_OK) == 0) {
			fp = popen("fw_printenv -c /var/run/gpon/fw_env_factory.config 2>/dev/null", "r");
			if (fp) {
				if (id_load_factory_stream(id, fp, mtd, cmdline) == 0)
					factory_ok = 1;
				if (pclose(fp) != 0)
					factory_ok = 0;
				fp = NULL;
			}
			if (factory_ok && !id->v[ID_SERIAL].present &&
			    !id->v[ID_MAC_HOST].present &&
			    !id->v[ID_MAC_LCT].present)
				factory_ok = 0;
			if (!factory_ok)
				id_reset(id);
		}
		if (!factory_ok) {
			fp = popen("fw_printenv 2>/dev/null", "r");
			if (!fp) {
				id_log(LOG_WARNING, "fw_printenv unavailable");
			} else {
				if (id_load_factory_stream(id, fp, mtd, cmdline) == 0)
					factory_ok = 1;
				if (pclose(fp) != 0) {
					id_log(LOG_WARNING, "fw_printenv failed");
					factory_ok = 0;
				}
				fp = NULL;
			}
		}
	}
	if (!factory_ok) {
		/* Drop whatever a failed read may have parsed: only trusted
		 * sources (UCI) may fill the file; absent stays absent. */
		id_reset(id);
	}

	if (uci_path && uci_path[0]) {
		fp = fopen(uci_path, "r");
		if (!fp)
			id_log(LOG_WARNING, "cannot read GPON_IDENTITY_UCI");
		else {
			id_apply_uci_stream(id, fp);
			fclose(fp);
		}
	} else {
		fp = popen("uci -q show gpon.identity 2>/dev/null", "r");
		if (fp) {
			id_apply_uci_stream(id, fp);
			pclose(fp);
		}
	}
	id_derive_vendor(id);
	if (!factory_ok && require_factory) {
		/* Degraded mode: UCI alone carries a usable ranging identity. */
		if (id->v[ID_SERIAL].present && id->v[ID_PLOAM_PASSWORD].present) {
			id_log(LOG_WARNING, "factory env unavailable; identity from UCI only");
		} else {
			id_log(LOG_ERR, "factory env unavailable; identity left unchanged");
			rc = -1;
		}
	}
out:
	free(mtd);
	free(cmdline);
	return rc;
}

static int write_identity(void)
{
	struct gpon_id id;
	const char *out_path;
	char body[ID_BODY_MAX];
	char *old = NULL;
	char notice[160];
	int truncated = 0;
	int rc = 1;

	memset(&id, 0, sizeof(id));
	if (load_identity(&id, 1) != 0)
		return 1;
	if (id_render_file(&id, body, sizeof(body)) != 0) {
		id_log(LOG_ERR, "identity file render failed");
		return 1;
	}
	out_path = ID_GETENV("GPON_IDENTITY_OUT");
	if (!out_path || !out_path[0])
		out_path = ID_FILE_DEFAULT;
	old = read_path(out_path, ID_BODY_MAX, &truncated);
	if (id_write_file(out_path, body) != 0) {
		id_log(LOG_ERR, "cannot write %s", out_path);
		goto out;
	}
	if (old && id_ranging_notice(old, body, notice, sizeof(notice)))
		id_log(LOG_NOTICE, "%s", notice);
	rc = 0;
out:
	free(old);
	return rc;
}

int main(int argc, char **argv)
{
	struct gpon_id id;
	char buf[ID_BODY_MAX];
	int mode = 0;

	if (argc > 2) {
		usage();
		return 2;
	}
	if (argc == 2) {
		if (strcmp(argv[1], "--reload") == 0)
			mode = 0;
		else if (strcmp(argv[1], "--json") == 0)
			mode = 1;
		else if (strcmp(argv[1], "--mac-lines") == 0)
			mode = 2;
		else if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
			usage();
			return 0;
		} else {
			usage();
			return 2;
		}
	}

	openlog("gpon-identity", LOG_PID, LOG_DAEMON);
	if (mode == 0)
		return write_identity();

	memset(&id, 0, sizeof(id));
	if (load_identity(&id, 0) != 0)
		return 1;
	if (mode == 1) {
		if (id_render_json(&id, buf, sizeof(buf)) != 0) {
			id_log(LOG_ERR, "json render failed");
			return 1;
		}
	} else if (id_render_mac_lines(&id, buf, sizeof(buf)) != 0) {
		id_log(LOG_ERR, "mac render failed");
		return 1;
	}
	if (fputs(buf, stdout) == EOF)
		return 1;
	return 0;
}
