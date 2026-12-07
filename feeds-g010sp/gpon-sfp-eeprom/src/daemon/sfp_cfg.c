/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "sfp_cfg.h"
#include "sfp_log.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_UCI
#include <uci.h>
#endif

void sfp_cfg_init(struct sfp_cfg *c)
{
	memset(c, 0, sizeof *c);
	c->host_quirk = 0;
	c->sync_option = 1;
	c->addr[0] = 0x50;
	c->addr[1] = 0x51;
}

static int parse_bool(const char *val, int *out)
{
	if (!strcmp(val, "1") || !strcmp(val, "yes") || !strcmp(val, "on") ||
	    !strcmp(val, "true")) {
		*out = 1;
		return 0;
	}
	if (!strcmp(val, "0") || !strcmp(val, "no") || !strcmp(val, "off") ||
	    !strcmp(val, "false")) {
		*out = 0;
		return 0;
	}
	return -1;
}

static int parse_i(const char *val, long *out)
{
	char *end = NULL;
	long v;

	errno = 0;
	v = strtol(val, &end, 0);
	if (errno || end == val || *end != '\0')
		return -1;
	*out = v;
	return 0;
}

static int store_text(char *dst, size_t max, const char *val)
{
	size_t n = strlen(val);
	size_t i;

	if (n == 0 || n > max)
		return -1;
	for (i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)val[i];

		if (ch < 0x20 || ch > 0x7e)
			return -1;
	}
	memcpy(dst, val, n + 1);
	return 0;
}

static int store_oui(const char *val, uint32_t *oui)
{
	char buf[8];
	unsigned i;
	unsigned long v;
	const char *p = val;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
		p += 2;
	if (strchr(p, ':')) {
		unsigned b0, b1, b2;

		if (sscanf(p, "%2x:%2x:%2x", &b0, &b1, &b2) != 3)
			return -1;
		if (strlen(p) != 8)
			return -1;
		*oui = ((uint32_t)b0 << 16) | ((uint32_t)b1 << 8) | b2;
		return 0;
	}
	if (strlen(p) != 6)
		return -1;
	for (i = 0; i < 6; i++) {
		if (!isxdigit((unsigned char)p[i]))
			return -1;
		buf[i] = p[i];
	}
	buf[6] = '\0';
	v = strtoul(buf, NULL, 16);
	*oui = (uint32_t)v;
	return 0;
}

static int store_hex(char *dst, const char *val)
{
	size_t n = strlen(val);
	size_t i;

	if (n == 0)
		return 1;
	if ((n & 1) || n / 2 > SFF_EE_SIZE)
		return -1;
	for (i = 0; i < n; i++) {
		if (!isxdigit((unsigned char)val[i]))
			return -1;
	}
	memcpy(dst, val, n + 1);
	return 0;
}

int sfp_cfg_set(struct sfp_cfg *c, const char *key, const char *val)
{
	long n;
	int b;
	int rc;

	if (!key || !val)
		return 1;
	if (!strcmp(key, "host_quirk")) {
		if (parse_bool(val, &b))
			goto bad;
		c->host_quirk = b;
		return 0;
	}
	if (!strcmp(key, "eeprom") || !strcmp(key, "eeprom_sync_option")) {
		if (parse_i(val, &n))
			goto bad;
		c->sync_option = (int)n;
		return 0;
	}
	if (!strcmp(key, "falcon_sgmii_mode")) {
		if (parse_i(val, &n))
			goto bad;
		c->sgmii_mode = (int)n;
		c->sgmii_set = 1;
		return 0;
	}
	if (!strcmp(key, "addr_eeprom_0") || !strcmp(key, "addr_eeprom_1")) {
		if (parse_i(val, &n) || n < 0 || n > 255)
			goto bad;
		c->addr[key[12] == '1'] = (unsigned)n;
		return 0;
	}
	if (!strcmp(key, "vendor_name")) {
		if (!val[0])
			return 0;
		if (store_text(c->vendor_name, 16, val))
			goto bad;
		c->vendor_name_set = 1;
		return 0;
	}
	if (!strcmp(key, "vendor_partno")) {
		if (!val[0])
			return 0;
		if (store_text(c->vendor_partno, 16, val))
			goto bad;
		c->vendor_partno_set = 1;
		return 0;
	}
	if (!strcmp(key, "vendor_rev")) {
		if (!val[0])
			return 0;
		if (store_text(c->vendor_rev, 4, val))
			goto bad;
		c->vendor_rev_set = 1;
		return 0;
	}
	if (!strcmp(key, "serial_no")) {
		if (!val[0])
			return 0;
		if (store_text(c->serial_no, 16, val))
			goto bad;
		c->serial_set = 1;
		return 0;
	}
	if (!strcmp(key, "datecode")) {
		if (!val[0])
			return 0;
		if (store_text(c->datecode, 8, val))
			goto bad;
		c->date_set = 1;
		return 0;
	}
	if (!strcmp(key, "vendor_oui")) {
		if (!val[0])
			return 0;
		if (store_oui(val, &c->oui))
			goto bad;
		c->oui_set = 1;
		return 0;
	}
	if (!strcmp(key, "data_eeprom_0") || !strcmp(key, "data_eeprom_1")) {
		int which = key[12] == '1';

		rc = store_hex(c->data_hex[which], val);
		if (rc < 0)
			goto bad;
		if (rc == 0)
			c->data_hex_set[which] = 1;
		return 0;
	}
	return 0;

bad:
	c->ignored++;
	sfp_log(LOG_WARNING, "ignored invalid sfp_eeprom.%s", key);
	return 1;
}

static void strip_comment(char *s)
{
	int q = 0;
	char *p;

	for (p = s; *p; p++) {
		if (*p == '\'' || *p == '"')
			q = !q;
		else if (*p == '#' && !q) {
			*p = '\0';
			break;
		}
	}
}

static void trim(char *s)
{
	char *e;
	char *p = s;

	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	if (p != s)
		memmove(s, p, strlen(p) + 1);
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
			 e[-1] == '\n'))
		*--e = '\0';
}

static void unquote(char *s)
{
	size_t n = strlen(s);

	if (n >= 2 && (s[0] == '\'' || s[0] == '"') && s[n - 1] == s[0]) {
		s[n - 1] = '\0';
		memmove(s, s + 1, n - 1);
	}
}

static int parse_named(struct sfp_cfg *c, const char *path, const char *want,
		       int only_sync)
{
	FILE *f;
	char line[1280];
	int in = 0;

	f = fopen(path, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof line, f)) {
		char *sp;
		char *type;
		char *name;
		char *key;
		char *val;

		if (strchr(line, '\n') == NULL && !feof(f)) {
			int ch;

			while ((ch = fgetc(f)) != EOF && ch != '\n')
				;
			continue;
		}
		strip_comment(line);
		trim(line);
		if (!line[0])
			continue;
		sp = line;
		while (*sp && *sp != ' ' && *sp != '\t')
			sp++;
		if (*sp)
			*sp++ = '\0';
		while (*sp == ' ' || *sp == '\t')
			sp++;
		if (!strcmp(line, "config")) {
			type = sp;
			while (*sp && *sp != ' ' && *sp != '\t')
				sp++;
			if (*sp)
				*sp++ = '\0';
			while (*sp == ' ' || *sp == '\t')
				sp++;
			name = sp;
			unquote(name);
			if (name[0])
				in = !strcmp(name, want);
			else
				in = !strcmp(type, want);
			continue;
		}
		if (!in || strcmp(line, "option") != 0)
			continue;
		key = sp;
		while (*sp && *sp != ' ' && *sp != '\t')
			sp++;
		if (*sp)
			*sp++ = '\0';
		while (*sp == ' ' || *sp == '\t')
			sp++;
		val = sp;
		unquote(val);
		if (only_sync && strcmp(key, "eeprom_sync_option") != 0)
			continue;
		sfp_cfg_set(c, key, val);
	}
	fclose(f);
	return 0;
}

int sfp_cfg_parse_file(struct sfp_cfg *c, const char *path)
{
	return parse_named(c, path, "default", 0);
}

int sfp_cfg_parse_sys(struct sfp_cfg *c, const char *path)
{
	if (parse_named(c, path, "features", 1) < 0)
		return 0;
	return 0;
}

#ifdef HAVE_UCI
static void apply_section(struct sfp_cfg *c, struct uci_context *ctx,
			  struct uci_section *s, int only_sync)
{
	static const char *keys[] = {
		"host_quirk", "eeprom", "eeprom_sync_option",
		"falcon_sgmii_mode", "addr_eeprom_0", "addr_eeprom_1",
		"vendor_name", "vendor_partno", "vendor_rev", "vendor_oui",
		"serial_no", "datecode", "data_eeprom_0", "data_eeprom_1",
	};
	unsigned i;

	for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
		const char *v;

		if (only_sync && strcmp(keys[i], "eeprom_sync_option") != 0)
			continue;
		v = uci_lookup_option_string(ctx, s, keys[i]);
		if (v)
			sfp_cfg_set(c, keys[i], v);
	}
}

static int load_one(struct sfp_cfg *c, struct uci_context *ctx,
		    const char *pkg_name, const char *section, int only_sync)
{
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	int rc;

	rc = uci_load(ctx, pkg_name, &pkg);
	if (rc != UCI_OK || !pkg)
		return rc == UCI_ERR_NOTFOUND ? 0 : -1;
	s = uci_lookup_section(ctx, pkg, section);
	if (s)
		apply_section(c, ctx, s, only_sync);
	return 0;
}

int sfp_cfg_load(struct sfp_cfg *c, const char *confdir)
{
	struct uci_context *ctx = uci_alloc_context();
	int rc;

	if (!ctx)
		return -1;
	if (confdir && uci_set_confdir(ctx, confdir)) {
		uci_free_context(ctx);
		return -1;
	}
	rc = load_one(c, ctx, "sfp_eeprom", "default", 0);
	if (rc == 0)
		rc = load_one(c, ctx, "sys", "features", 1);
	uci_free_context(ctx);
	if (rc)
		sfp_log(LOG_WARNING, "UCI load failed, EEPROM defaults kept");
	return 0;
}

static int hex_of(const uint8_t img[SFF_EE_SIZE], char out[SFP_CFG_HEX])
{
	static const char *digits = "0123456789abcdef";
	unsigned i;

	for (i = 0; i < SFF_EE_SIZE; i++) {
		out[2 * i] = digits[img[i] >> 4];
		out[2 * i + 1] = digits[img[i] & 0xf];
	}
	out[SFF_EE_SIZE * 2] = '\0';
	return 0;
}

static int uci_put(struct uci_context *ctx, const char *key, const char *hex)
{
	char buf[64 + SFP_CFG_HEX];
	struct uci_ptr ptr;
	int rc;

	snprintf(buf, sizeof buf, "sfp_eeprom.default.%s=%s", key, hex);
	memset(&ptr, 0, sizeof ptr);
	rc = uci_lookup_ptr(ctx, &ptr, buf, true);
	if (rc != UCI_OK)
		return -1;
	if (uci_set(ctx, &ptr) != UCI_OK)
		return -1;
	if (!ptr.p)
		return -1;
	if (uci_save(ctx, ptr.p) != UCI_OK)
		return -1;
	if (uci_commit(ctx, &ptr.p, false) != UCI_OK)
		return -1;
	return 0;
}

int sfp_cfg_store_images(const char *confdir, const uint8_t a0[SFF_EE_SIZE],
			 const uint8_t a2[SFF_EE_SIZE])
{
	struct uci_context *ctx;
	char h0[SFP_CFG_HEX];
	char h1[SFP_CFG_HEX];
	int rc;

	ctx = uci_alloc_context();
	if (!ctx)
		return -1;
	if (confdir && uci_set_confdir(ctx, confdir)) {
		uci_free_context(ctx);
		return -1;
	}
	hex_of(a0, h0);
	hex_of(a2, h1);
	rc = uci_put(ctx, "data_eeprom_0", h0);
	if (rc == 0)
		rc = uci_put(ctx, "data_eeprom_1", h1);
	uci_free_context(ctx);
	if (rc)
		sfp_log(LOG_WARNING, "EEPROM image was not written back to UCI");
	else
		sfp_log(LOG_INFO, "persisted sfp_eeprom image");
	return rc;
}
#else
int sfp_cfg_load(struct sfp_cfg *c, const char *confdir)
{
	char path[512];
	const char *dir = confdir ? confdir : "/etc/config";

	snprintf(path, sizeof path, "%s/sfp_eeprom", dir);
	if (sfp_cfg_parse_file(c, path) < 0)
		sfp_log(LOG_WARNING, "no %s, EEPROM defaults kept", path);
	snprintf(path, sizeof path, "%s/sys", dir);
	sfp_cfg_parse_sys(c, path);
	return 0;
}

int sfp_cfg_store_images(const char *confdir, const uint8_t a0[SFF_EE_SIZE],
			 const uint8_t a2[SFF_EE_SIZE])
{
	(void)confdir;
	(void)a0;
	(void)a2;
	sfp_log(LOG_WARNING, "UCI write-back needs libuci");
	return -1;
}
#endif

static void put_if(uint8_t img[SFF_EE_SIZE], unsigned off, unsigned len,
		   int isset, const char *val)
{
	if (isset)
		sff_put_string(img, off, len, val);
}

int sfp_cfg_build(const struct sfp_cfg *c, uint8_t a0[SFF_EE_SIZE],
		  uint8_t a2[SFF_EE_SIZE])
{
	static const struct sff_range a0_restricted[] = {
		{ 20, 16 }, { 40, 16 }, { 56, 4 }, { 68, 16 },
		{ 84, 8 },  { 96, 32 }, { 128, 128 },
	};
	static const struct sff_range a2_hi[] = {
		{ 128, 128 },
	};
	static const struct sff_range a0_all[] = {
		{ 0, 256 },
	};
	int profile = c->sync_option;

	sff_default_a0(a0);
	sff_default_a2(a2);
	if (profile == 1) {
		if (c->data_hex_set[0])
			sff_hex_overlay(a0, c->data_hex[0], a0_restricted,
					(int)(sizeof a0_restricted /
					      sizeof a0_restricted[0]));
		if (c->data_hex_set[1])
			sff_hex_overlay(a2, c->data_hex[1], a2_hi, 1);
	} else if (profile == 2) {
		if (c->data_hex_set[0])
			sff_hex_overlay(a0, c->data_hex[0], a0_all, 1);
		if (c->data_hex_set[1])
			sff_hex_overlay(a2, c->data_hex[1], a2_hi, 1);
	}

	if (c->host_quirk) {
		if (!c->vendor_name_set)
			sff_put_string(a0, 20, 16, "HUAWEI");
		if (!c->vendor_partno_set)
			sff_put_string(a0, 40, 16, "MA5671A");
	} else {
		if (!c->vendor_name_set)
			sff_put_string(a0, 20, 16, "ALCL");
		if (!c->vendor_partno_set)
			sff_put_string(a0, 40, 16, "G-010S-P");
	}
	put_if(a0, 20, 16, c->vendor_name_set, c->vendor_name);
	put_if(a0, 40, 16, c->vendor_partno_set, c->vendor_partno);
	put_if(a0, 56, 4, c->vendor_rev_set, c->vendor_rev);
	put_if(a0, 68, 16, c->serial_set, c->serial_no);
	put_if(a0, 84, 8, c->date_set, c->datecode);
	if (c->oui_set)
		sff_put_oui(a0, c->oui);

	/* Unrestricted does not run bitrate_config or the Turris byte-6 patch. */
	if (profile != 2) {
		sff_apply_bitrate(a0, c->sgmii_mode, c->sgmii_set);
		sff_apply_turris(a0);
	}
	sff_checksum(a0, 1);
	sff_checksum(a2, 0);
	return 0;
}
