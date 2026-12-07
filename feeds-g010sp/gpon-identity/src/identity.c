/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Factory U-Boot keys this reader understands (names only; values stay
 * on the stick):
 *   ont_serial, else nSerial     -> serial
 *   ont_password, else nPassword -> ploam_password
 *   registration_id         -> registration_id
 *   vendor_id               -> vendor_id
 *   hw_version, else ont_version -> hw_version
 *   equipment_id            -> equipment_id
 *   omcc_version            -> omcc_version
 *   image0_version          -> sw_version0
 *   image1_version          -> sw_version1
 *   committed_image         -> sw_committed (0 or 1)
 *   image0_is_valid         -> sw_valid0 (0 or 1; missing or invalid -> 0)
 *   image1_is_valid         -> sw_valid1 (same)
 * The two valid flags are read from the env only. This reader never writes
 * them back. After a successful env parse they are always present: a missing
 * or invalid flag is published as 0, which is what ME 7 is_valid must say.
 * UCI may override, the same way as sw_version. A failed env read does not
 * invent them (UCI-only file stays without the keys).
 *   ethaddr                 -> mac_lct; mac_host is octet 5 + 2 (mod 256)
 * ont_* wins when the key is present, even if the value is invalid: a bad
 * ont_serial must not silently become nSerial. nPassword is the same 10-byte
 * secret as ont_password (ASCII, 20 hex, or ten "0xHH"); id_normalize stores
 * it as 20 lowercase hex digits. Ten 0x00 bytes are a real password: factory
 * onu.sh passes UCI nPassword straight to `onu gtccs` and the driver copies
 * them. Factory sys.sh never reads env nPassword (only a non-empty
 * ont_password) and the UCI default is 0x30 x 10, not "omit the key".
 * gSerial is ignored. On the sticks checked it is the module serial, equal
 * to nSerial (stick 2 only differs by hex case), while ont_serial on the
 * production stick is a different value. The factory sys.sh programs PLOAM
 * from ont_serial into UCI gpon.ploam.nSerial and never reads gSerial, so
 * gSerial is not a fallback for the serial the OLT sees.
 * sw_active is the booted slot: mtd name "image1" means slot 0 is running
 * (the bootloader renames the booted partition to "linux"), "image0" means
 * slot 1. If neither name is decisive, sw_active follows sw_committed.
 */
#include "identity.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <sys/stat.h>
#include <unistd.h>

#define ID_LINE_MAX 320

static const char *const field_names[ID_FIELD_COUNT] = {
	"serial",
	"ploam_password",
	"registration_id",
	"vendor_id",
	"hw_version",
	"equipment_id",
	"omcc_version",
	"sw_version0",
	"sw_version1",
	"sw_active",
	"sw_committed",
	"sw_valid0",
	"sw_valid1",
	"mac_host",
	"mac_lct",
};

_Static_assert(sizeof(field_names) / sizeof(field_names[0]) == ID_FIELD_COUNT,
	       "field_names");

static id_log_fn log_hook;

void id_set_log_hook(id_log_fn fn)
{
	log_hook = fn;
}

void id_log(int pri, const char *fmt, ...)
{
	char msg[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	msg[sizeof(msg) - 1] = '\0';

	if (log_hook) {
		log_hook(pri, msg);
		return;
	}
	if (!getenv("GPON_IDENTITY_NO_SYSLOG"))
		syslog(pri, "%s", msg);
	fprintf(stderr, "gpon-identity: %s\n", msg);
}

const char *id_field_name(enum id_field field)
{
	if ((int)field < 0 || field >= ID_FIELD_COUNT)
		return "unknown";
	return field_names[field];
}

void id_reset(struct gpon_id *id)
{
	memset(id, 0, sizeof(*id));
}

static int hex_nibble(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int is_printable(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];

		if (c < 0x20 || c > 0x7e)
			return 0;
	}
	return 1;
}

static void bytes_to_hex(const unsigned char *in, size_t n, char *out)
{
	static const char hexd[] = "0123456789abcdef";
	size_t i;

	for (i = 0; i < n; i++) {
		out[i * 2] = hexd[in[i] >> 4];
		out[i * 2 + 1] = hexd[in[i] & 0x0f];
	}
	out[n * 2] = '\0';
}

static int parse_hex_bytes(const char *s, size_t expect, unsigned char *out)
{
	size_t i;

	if (strlen(s) != expect * 2)
		return -1;
	for (i = 0; i < expect; i++) {
		int h = hex_nibble((unsigned char)s[i * 2]);
		int l = hex_nibble((unsigned char)s[i * 2 + 1]);

		if (h < 0 || l < 0)
			return -1;
		out[i] = (unsigned char)((h << 4) | l);
	}
	return 0;
}

/* Exactly `expect` tokens of the form 0xHH, single spaces, no trailing space. */
static int parse_0x_list(const char *s, size_t expect, unsigned char *out)
{
	size_t n = 0;
	const char *p = s;

	if (!*p)
		return -1;
	for (;;) {
		int h, l;

		if (p[0] != '0' || (p[1] != 'x' && p[1] != 'X'))
			return -1;
		h = hex_nibble((unsigned char)p[2]);
		l = hex_nibble((unsigned char)p[3]);
		if (h < 0 || l < 0)
			return -1;
		if (n >= expect)
			return -1;
		out[n++] = (unsigned char)((h << 4) | l);
		p += 4;
		if (*p == '\0')
			break;
		if (*p != ' ')
			return -1;
		p++;
		if (*p == '\0')
			return -1;
	}
	return n == expect ? 0 : -1;
}

static int norm_secret(const char *raw, size_t ascii_max, size_t nbytes,
		       char *out, size_t out_sz)
{
	unsigned char buf[36];
	size_t len;

	if (nbytes > sizeof(buf) || out_sz < nbytes * 2 + 1)
		return -1;
	len = strlen(raw);
	if (len == 0 || len >= ID_RAW_MAX)
		return -1;
	memset(buf, 0, sizeof(buf));
	if (parse_0x_list(raw, nbytes, buf) != 0 &&
	    parse_hex_bytes(raw, nbytes, buf) != 0) {
		if (len > ascii_max || !is_printable(raw, len))
			return -1;
		memcpy(buf, raw, len);
	}
	bytes_to_hex(buf, nbytes, out);
	return 0;
}

static int norm_serial(const char *raw, char *out, size_t out_sz)
{
	int i;

	if (strlen(raw) != 12 || out_sz < 13)
		return -1;
	for (i = 0; i < 4; i++) {
		char c = raw[i];

		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		if (c < 'A' || c > 'Z')
			return -1;
		out[i] = c;
	}
	for (i = 4; i < 12; i++) {
		int n = hex_nibble((unsigned char)raw[i]);

		if (n < 0)
			return -1;
		out[i] = (char)(n < 10 ? '0' + n : 'A' + (n - 10));
	}
	out[12] = '\0';
	return 0;
}

static int norm_bounded_text(const char *raw, size_t maxlen, char *out, size_t out_sz)
{
	size_t n = strlen(raw);

	if (n < 1 || n > maxlen || out_sz < n + 1 || !is_printable(raw, n))
		return -1;
	memcpy(out, raw, n + 1);
	return 0;
}

static int norm_omcc(const char *raw, char *out, size_t out_sz)
{
	const char *p = raw;
	unsigned v = 0;
	int digits = 0;

	if (out_sz < 3)
		return -1;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
		p += 2;
	if (*p == '\0')
		return -1;
	for (; *p; p++) {
		int n = hex_nibble((unsigned char)*p);

		if (n < 0)
			return -1;
		digits++;
		if (digits > 2)
			return -1;
		v = (v << 4) | (unsigned)n;
	}
	snprintf(out, out_sz, "%02x", v);
	return 0;
}

static int norm_bit(const char *raw, char *out, size_t out_sz)
{
	if (out_sz < 2)
		return -1;
	if ((raw[0] != '0' && raw[0] != '1') || raw[1] != '\0')
		return -1;
	out[0] = raw[0];
	out[1] = '\0';
	return 0;
}

static int norm_mac(const char *raw, char *out, size_t out_sz)
{
	unsigned b[6];
	int i;

	if (strlen(raw) != 17 || out_sz < 18)
		return -1;
	for (i = 0; i < 17; i++) {
		if ((i % 3) == 2) {
			if (raw[i] != ':')
				return -1;
		} else if (hex_nibble((unsigned char)raw[i]) < 0) {
			return -1;
		}
	}
	for (i = 0; i < 6; i++) {
		int h = hex_nibble((unsigned char)raw[i * 3]);
		int l = hex_nibble((unsigned char)raw[i * 3 + 1]);

		b[i] = (unsigned)((h << 4) | l);
	}
	/* Unicast only: multicast/broadcast (bit 0 of octet 0) and all-zero
	 * make netifd fail to set the address and leave the iface down. */
	if ((b[0] & 1u) ||
	    !(b[0] | b[1] | b[2] | b[3] | b[4] | b[5]))
		return -1;
	snprintf(out, out_sz, "%02x:%02x:%02x:%02x:%02x:%02x",
		 b[0], b[1], b[2], b[3], b[4], b[5]);
	return 0;
}

int id_normalize(enum id_field field, const char *raw, char *out, size_t out_sz)
{
	if (!raw || !out)
		return -1;
	switch (field) {
	case ID_SERIAL:
		return norm_serial(raw, out, out_sz);
	case ID_PLOAM_PASSWORD:
		return norm_secret(raw, 10, 10, out, out_sz);
	case ID_REGISTRATION_ID:
		return norm_secret(raw, 36, 36, out, out_sz);
	case ID_VENDOR_ID:
		return norm_bounded_text(raw, 4, out, out_sz);
	case ID_HW_VERSION:
	case ID_SW_VERSION0:
	case ID_SW_VERSION1:
		return norm_bounded_text(raw, 14, out, out_sz);
	case ID_EQUIPMENT_ID:
		return norm_bounded_text(raw, 20, out, out_sz);
	case ID_OMCC_VERSION:
		return norm_omcc(raw, out, out_sz);
	case ID_SW_ACTIVE:
	case ID_SW_COMMITTED:
	case ID_SW_VALID0:
	case ID_SW_VALID1:
		return norm_bit(raw, out, out_sz);
	case ID_MAC_HOST:
	case ID_MAC_LCT:
		return norm_mac(raw, out, out_sz);
	default:
		return -1;
	}
}

static void id_put(struct gpon_id *id, enum id_field field, const char *norm,
		   unsigned char source)
{
	snprintf(id->v[field].text, sizeof(id->v[field].text), "%s", norm);
	id->v[field].present = 1;
	id->v[field].source = source;
}

static void id_set_factory(struct gpon_id *id, enum id_field field, const char *raw)
{
	char norm[ID_NORM_MAX];

	if (!raw || raw[0] == '\0')
		return;
	if (id->v[field].present)
		return;
	if (id_normalize(field, raw, norm, sizeof(norm)) != 0) {
		id_log(LOG_WARNING, "ignoring invalid factory %s", id_field_name(field));
		return;
	}
	id_put(id, field, norm, ID_SRC_FACTORY);
}

struct env_acc {
	char ont_serial[ID_RAW_MAX];
	char n_serial[ID_RAW_MAX];
	char ont_password[ID_RAW_MAX];
	char n_password[ID_RAW_MAX];
	char registration_id[ID_RAW_MAX];
	char vendor_id[ID_RAW_MAX];
	char hw_version[ID_RAW_MAX];
	char ont_version[ID_RAW_MAX];
	char equipment_id[ID_RAW_MAX];
	char omcc_version[ID_RAW_MAX];
	char image0_version[ID_RAW_MAX];
	char image1_version[ID_RAW_MAX];
	char committed_image[ID_RAW_MAX];
	char image0_is_valid[ID_RAW_MAX];
	char image1_is_valid[ID_RAW_MAX];
	char ethaddr[ID_RAW_MAX];
	unsigned char has_ont_serial;
	unsigned char has_n_serial;
	unsigned char has_ont_password;
	unsigned char has_n_password;
	unsigned char has_registration_id;
	unsigned char has_vendor_id;
	unsigned char has_hw_version;
	unsigned char has_ont_version;
	unsigned char has_equipment_id;
	unsigned char has_omcc_version;
	unsigned char has_image0_version;
	unsigned char has_image1_version;
	unsigned char has_committed_image;
	unsigned char has_image0_is_valid;
	unsigned char has_image1_is_valid;
	unsigned char has_ethaddr;
	unsigned char ethaddr_overlong;
	unsigned char ont_serial_overlong;
	unsigned char n_serial_overlong;
	unsigned char ont_password_overlong;
	unsigned char n_password_overlong;
	unsigned char registration_overlong;
	unsigned char vendor_overlong;
	unsigned char hw_overlong;
	unsigned char ont_version_overlong;
	unsigned char equipment_overlong;
	unsigned char omcc_overlong;
	unsigned char image0_overlong;
	unsigned char image1_overlong;
	unsigned char committed_overlong;
	unsigned char image0_valid_overlong;
	unsigned char image1_valid_overlong;
};

static void remember(char *dst, unsigned char *has, unsigned char *overlong,
		     const char *val)
{
	size_t n;

	if (*has || *overlong)
		return;
	n = strlen(val);
	if (n >= ID_RAW_MAX) {
		*overlong = 1;
		return;
	}
	memcpy(dst, val, n + 1);
	*has = 1;
}

static void ingest_env_line(struct env_acc *acc, const char *line)
{
	const char *eq;
	char key[64];
	size_t klen;
	const char *val;

	if (line[0] == '\0' || line[0] == '#')
		return;
	eq = strchr(line, '=');
	if (!eq || eq == line)
		return;
	klen = (size_t)(eq - line);
	if (klen >= sizeof(key))
		return;
	memcpy(key, line, klen);
	key[klen] = '\0';
	val = eq + 1;

	if (strcmp(key, "ont_serial") == 0)
		remember(acc->ont_serial, &acc->has_ont_serial,
			 &acc->ont_serial_overlong, val);
	else if (strcmp(key, "nSerial") == 0)
		remember(acc->n_serial, &acc->has_n_serial,
			 &acc->n_serial_overlong, val);
	else if (strcmp(key, "ont_password") == 0)
		remember(acc->ont_password, &acc->has_ont_password,
			 &acc->ont_password_overlong, val);
	else if (strcmp(key, "nPassword") == 0)
		remember(acc->n_password, &acc->has_n_password,
			 &acc->n_password_overlong, val);
	else if (strcmp(key, "registration_id") == 0)
		remember(acc->registration_id, &acc->has_registration_id,
			 &acc->registration_overlong, val);
	else if (strcmp(key, "vendor_id") == 0)
		remember(acc->vendor_id, &acc->has_vendor_id,
			 &acc->vendor_overlong, val);
	else if (strcmp(key, "hw_version") == 0)
		remember(acc->hw_version, &acc->has_hw_version,
			 &acc->hw_overlong, val);
	else if (strcmp(key, "ont_version") == 0)
		remember(acc->ont_version, &acc->has_ont_version,
			 &acc->ont_version_overlong, val);
	else if (strcmp(key, "equipment_id") == 0)
		remember(acc->equipment_id, &acc->has_equipment_id,
			 &acc->equipment_overlong, val);
	else if (strcmp(key, "omcc_version") == 0)
		remember(acc->omcc_version, &acc->has_omcc_version,
			 &acc->omcc_overlong, val);
	else if (strcmp(key, "image0_version") == 0)
		remember(acc->image0_version, &acc->has_image0_version,
			 &acc->image0_overlong, val);
	else if (strcmp(key, "image1_version") == 0)
		remember(acc->image1_version, &acc->has_image1_version,
			 &acc->image1_overlong, val);
	else if (strcmp(key, "committed_image") == 0)
		remember(acc->committed_image, &acc->has_committed_image,
			 &acc->committed_overlong, val);
	else if (strcmp(key, "image0_is_valid") == 0)
		remember(acc->image0_is_valid, &acc->has_image0_is_valid,
			 &acc->image0_valid_overlong, val);
	else if (strcmp(key, "image1_is_valid") == 0)
		remember(acc->image1_is_valid, &acc->has_image1_is_valid,
			 &acc->image1_valid_overlong, val);
	else if (strcmp(key, "ethaddr") == 0)
		remember(acc->ethaddr, &acc->has_ethaddr,
			 &acc->ethaddr_overlong, val);
	/* gSerial, omci_loid, omci_lpw and every other key: ignore.
	 * gSerial duplicates the module serial (see the file header). */
}

static int line_key(const char *start, size_t n, char *key, size_t key_sz)
{
	size_t i = 0;
	size_t cap = n < 64 ? n : 64;

	while (i < cap && start[i] != '=' && start[i] != '\n' && start[i] != '\0')
		i++;
	if (i == 0 || i >= cap || i >= key_sz || start[i] != '=')
		return -1;
	memcpy(key, start, i);
	key[i] = '\0';
	return 0;
}

static void note_overlong_env(struct env_acc *acc, const char *start, size_t n)
{
	char key[64];

	if (line_key(start, n, key, sizeof(key)) != 0)
		return;
	if (strcmp(key, "ont_serial") == 0)
		acc->ont_serial_overlong = 1;
	else if (strcmp(key, "nSerial") == 0)
		acc->n_serial_overlong = 1;
	else if (strcmp(key, "ont_password") == 0)
		acc->ont_password_overlong = 1;
	else if (strcmp(key, "nPassword") == 0)
		acc->n_password_overlong = 1;
	else if (strcmp(key, "registration_id") == 0)
		acc->registration_overlong = 1;
	else if (strcmp(key, "vendor_id") == 0)
		acc->vendor_overlong = 1;
	else if (strcmp(key, "hw_version") == 0)
		acc->hw_overlong = 1;
	else if (strcmp(key, "ont_version") == 0)
		acc->ont_version_overlong = 1;
	else if (strcmp(key, "equipment_id") == 0)
		acc->equipment_overlong = 1;
	else if (strcmp(key, "omcc_version") == 0)
		acc->omcc_overlong = 1;
	else if (strcmp(key, "image0_version") == 0)
		acc->image0_overlong = 1;
	else if (strcmp(key, "image1_version") == 0)
		acc->image1_overlong = 1;
	else if (strcmp(key, "committed_image") == 0)
		acc->committed_overlong = 1;
	else if (strcmp(key, "image0_is_valid") == 0)
		acc->image0_valid_overlong = 1;
	else if (strcmp(key, "image1_is_valid") == 0)
		acc->image1_valid_overlong = 1;
	else if (strcmp(key, "ethaddr") == 0)
		acc->ethaddr_overlong = 1;
}

static int cmdline_ethaddr(const char *cmdline, char *out, size_t out_sz)
{
	const char *p;

	if (!cmdline)
		return -1;
	p = cmdline;
	while (*p) {
		while (*p == ' ')
			p++;
		if (*p == '\0')
			break;
		if (strncmp(p, "ethaddr=", 8) == 0) {
			size_t n = 0;

			p += 8;
			while (p[n] && p[n] != ' ' && n + 1 < out_sz) {
				out[n] = p[n];
				n++;
			}
			if (p[n] && p[n] != ' ')
				return -1;
			out[n] = '\0';
			return n ? 0 : -1;
		}
		while (*p && *p != ' ')
			p++;
	}
	return -1;
}

static int mac_shift(const char *mac, unsigned add, char *out, size_t out_sz)
{
	unsigned b[6];
	int i;

	if (norm_mac(mac, out, out_sz) != 0)
		return -1;
	for (i = 0; i < 6; i++) {
		int h = hex_nibble((unsigned char)out[i * 3]);
		int l = hex_nibble((unsigned char)out[i * 3 + 1]);

		b[i] = (unsigned)((h << 4) | l);
	}
	b[4] = (b[4] + add) & 0xffu;
	snprintf(out, out_sz, "%02x:%02x:%02x:%02x:%02x:%02x",
		 b[0], b[1], b[2], b[3], b[4], b[5]);
	return 0;
}

static int mtd_has_name(const char *mtd, const char *quoted)
{
	return mtd && strstr(mtd, quoted) != NULL;
}

static void apply_macs(struct gpon_id *id, const char *mac)
{
	char lct[ID_NORM_MAX];
	char host[ID_NORM_MAX];

	if (mac_shift(mac, 0, lct, sizeof(lct)) != 0 ||
	    mac_shift(mac, 2, host, sizeof(host)) != 0) {
		id_log(LOG_WARNING, "ignoring invalid factory ethaddr");
		return;
	}
	id_put(id, ID_MAC_LCT, lct, ID_SRC_FACTORY);
	id_put(id, ID_MAC_HOST, host, ID_SRC_FACTORY);
}

static void finish_factory(struct gpon_id *id, const struct env_acc *acc,
			   const char *mtd_text, const char *cmdline)
{
	char cmd_mac[ID_RAW_MAX];
	int has0, has1;

	id_reset(id);
	if (acc->ont_serial_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s", id_field_name(ID_SERIAL));
	else if (acc->has_ont_serial)
		id_set_factory(id, ID_SERIAL, acc->ont_serial);
	else if (acc->n_serial_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s", id_field_name(ID_SERIAL));
	else if (acc->has_n_serial)
		id_set_factory(id, ID_SERIAL, acc->n_serial);

	if (acc->ont_password_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_PLOAM_PASSWORD));
	else if (acc->has_ont_password)
		id_set_factory(id, ID_PLOAM_PASSWORD, acc->ont_password);
	else if (acc->n_password_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_PLOAM_PASSWORD));
	else if (acc->has_n_password)
		id_set_factory(id, ID_PLOAM_PASSWORD, acc->n_password);

	if (acc->registration_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_REGISTRATION_ID));
	else if (acc->has_registration_id)
		id_set_factory(id, ID_REGISTRATION_ID, acc->registration_id);

	if (acc->vendor_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s", id_field_name(ID_VENDOR_ID));
	else if (acc->has_vendor_id)
		id_set_factory(id, ID_VENDOR_ID, acc->vendor_id);

	if (acc->hw_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s", id_field_name(ID_HW_VERSION));
	else if (acc->has_hw_version)
		id_set_factory(id, ID_HW_VERSION, acc->hw_version);
	if (!id->v[ID_HW_VERSION].present) {
		if (acc->ont_version_overlong)
			id_log(LOG_WARNING, "ignoring invalid factory %s",
			       id_field_name(ID_HW_VERSION));
		else if (acc->has_ont_version)
			id_set_factory(id, ID_HW_VERSION, acc->ont_version);
	}

	if (acc->equipment_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_EQUIPMENT_ID));
	else if (acc->has_equipment_id)
		id_set_factory(id, ID_EQUIPMENT_ID, acc->equipment_id);

	if (acc->omcc_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_OMCC_VERSION));
	else if (acc->has_omcc_version)
		id_set_factory(id, ID_OMCC_VERSION, acc->omcc_version);

	if (acc->image0_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_SW_VERSION0));
	else if (acc->has_image0_version)
		id_set_factory(id, ID_SW_VERSION0, acc->image0_version);

	if (acc->image1_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_SW_VERSION1));
	else if (acc->has_image1_version)
		id_set_factory(id, ID_SW_VERSION1, acc->image1_version);

	if (acc->committed_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_SW_COMMITTED));
	else if (acc->has_committed_image)
		id_set_factory(id, ID_SW_COMMITTED, acc->committed_image);

	/* Missing or garbage is 0: ME 7 is_valid must not stay "unknown".
	 * An invalid token is logged by name and then published as 0. */
	if (acc->image0_valid_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_SW_VALID0));
	else if (acc->has_image0_is_valid)
		id_set_factory(id, ID_SW_VALID0, acc->image0_is_valid);
	if (!id->v[ID_SW_VALID0].present)
		id_put(id, ID_SW_VALID0, "0", ID_SRC_FACTORY);

	if (acc->image1_valid_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory %s",
		       id_field_name(ID_SW_VALID1));
	else if (acc->has_image1_is_valid)
		id_set_factory(id, ID_SW_VALID1, acc->image1_is_valid);
	if (!id->v[ID_SW_VALID1].present)
		id_put(id, ID_SW_VALID1, "0", ID_SRC_FACTORY);

	if (acc->ethaddr_overlong)
		id_log(LOG_WARNING, "ignoring invalid factory ethaddr");
	else if (acc->has_ethaddr && acc->ethaddr[0])
		apply_macs(id, acc->ethaddr);
	else if (cmdline_ethaddr(cmdline, cmd_mac, sizeof(cmd_mac)) == 0)
		apply_macs(id, cmd_mac);

	has0 = mtd_has_name(mtd_text, "\"image0\"");
	has1 = mtd_has_name(mtd_text, "\"image1\"");
	if (has0 && !has1)
		id_put(id, ID_SW_ACTIVE, "1", ID_SRC_FACTORY);
	else if (has1 && !has0)
		id_put(id, ID_SW_ACTIVE, "0", ID_SRC_FACTORY);
	else if (id->v[ID_SW_COMMITTED].present)
		id->v[ID_SW_ACTIVE] = id->v[ID_SW_COMMITTED];
}

static void walk_text(const char *text, void (*on_line)(void *, const char *),
		      void (*on_over)(void *, const char *, size_t), void *ud)
{
	const char *p = text ? text : "";

	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t n = nl ? (size_t)(nl - p) : strlen(p);
		char line[ID_LINE_MAX];

		if (n > 0 && p[n - 1] == '\r')
			n--;
		if (n >= sizeof(line)) {
			if (on_over)
				on_over(ud, p, n);
		} else {
			memcpy(line, p, n);
			line[n] = '\0';
			on_line(ud, line);
		}
		if (!nl)
			break;
		p = nl + 1;
	}
}

static void on_env_line(void *ud, const char *line)
{
	ingest_env_line(ud, line);
}

static void on_env_over(void *ud, const char *start, size_t n)
{
	note_overlong_env(ud, start, n);
}

void id_load_factory_text(struct gpon_id *id, const char *env_text,
			  const char *mtd_text, const char *cmdline)
{
	struct env_acc acc;

	memset(&acc, 0, sizeof(acc));
	walk_text(env_text, on_env_line, on_env_over, &acc);
	finish_factory(id, &acc, mtd_text, cmdline);
}

static int foreach_stream_line(FILE *fp,
			       void (*on_line)(void *, const char *),
			       void (*on_over)(void *, const char *, size_t),
			       void *ud)
{
	char line[ID_LINE_MAX];
	char prefix[80];
	size_t n = 0;
	size_t pn = 0;
	int over = 0;
	int c;

	if (!fp)
		return -1;
	memset(line, 0, sizeof(line));
	memset(prefix, 0, sizeof(prefix));
	while ((c = fgetc(fp)) != EOF) {
		if (c == '\r')
			continue;
		if (c == '\n') {
			if (over)
				on_over(ud, prefix, pn);
			else {
				line[n] = '\0';
				on_line(ud, line);
			}
			n = 0;
			pn = 0;
			over = 0;
			continue;
		}
		if (over)
			continue;
		if (n + 1 >= sizeof(line)) {
			over = 1;
			continue;
		}
		line[n++] = (char)c;
		if (pn + 1 < sizeof(prefix))
			prefix[pn++] = (char)c;
	}
	if (n > 0 || over) {
		if (over)
			on_over(ud, prefix, pn);
		else {
			line[n] = '\0';
			on_line(ud, line);
		}
	}
	return 0;
}

int id_load_factory_stream(struct gpon_id *id, FILE *fp,
			   const char *mtd_text, const char *cmdline)
{
	struct env_acc acc;

	memset(&acc, 0, sizeof(acc));
	if (foreach_stream_line(fp, on_env_line, on_env_over, &acc) != 0) {
		finish_factory(id, &acc, mtd_text, cmdline);
		return -1;
	}
	finish_factory(id, &acc, mtd_text, cmdline);
	return 0;
}

void id_apply_uci(struct gpon_id *id, enum id_field field, const char *raw)
{
	char norm[ID_NORM_MAX];

	if (!raw || raw[0] == '\0')
		return;
	if (strlen(raw) >= ID_RAW_MAX ||
	    id_normalize(field, raw, norm, sizeof(norm)) != 0) {
		id->ignored[field] = 1;
		id_log(LOG_WARNING, "ignoring invalid UCI %s", id_field_name(field));
		return;
	}
	id_put(id, field, norm, ID_SRC_UCI);
	id->ignored[field] = 0;
}

static int field_by_name(const char *name)
{
	int i;

	for (i = 0; i < ID_FIELD_COUNT; i++) {
		if (strcmp(name, field_names[i]) == 0)
			return i;
	}
	return -1;
}

static int decode_uci_value(const char *src, char *val, size_t val_sz)
{
	size_t n = 0;

	if (src[0] != '\'') {
		size_t len = strlen(src);

		if (len >= val_sz)
			return -1;
		memcpy(val, src, len + 1);
		return 0;
	}
	src++;
	while (*src) {
		if (*src == '\'') {
			if (strncmp(src, "'\\''", 4) == 0) {
				if (n + 1 >= val_sz)
					return -1;
				val[n++] = '\'';
				src += 4;
				continue;
			}
			val[n] = '\0';
			return 0;
		}
		if (n + 1 >= val_sz)
			return -1;
		val[n++] = *src++;
	}
	return -1;
}

static void apply_uci_line(struct gpon_id *id, const char *line)
{
	static const char pfx[] = "gpon.identity.";
	const char *eq;
	char key[64];
	char val[ID_RAW_MAX];
	size_t klen;
	int field;

	if (strncmp(line, pfx, sizeof(pfx) - 1) != 0)
		return;
	eq = strchr(line + sizeof(pfx) - 1, '=');
	if (!eq) {
		id_log(LOG_WARNING, "ignoring invalid UCI line");
		return;
	}
	klen = (size_t)(eq - (line + sizeof(pfx) - 1));
	if (klen == 0 || klen >= sizeof(key)) {
		id_log(LOG_WARNING, "ignoring invalid UCI line");
		return;
	}
	memcpy(key, line + sizeof(pfx) - 1, klen);
	key[klen] = '\0';
	field = field_by_name(key);
	if (decode_uci_value(eq + 1, val, sizeof(val)) != 0) {
		if (field >= 0) {
			id->ignored[field] = 1;
			id_log(LOG_WARNING, "ignoring invalid UCI %s", id_field_name((enum id_field)field));
		} else {
			id_log(LOG_WARNING, "ignoring invalid UCI line");
		}
		return;
	}
	if (field < 0) {
		id_log(LOG_WARNING, "ignoring unknown UCI %s", key);
		return;
	}
	id_apply_uci(id, (enum id_field)field, val);
}

static void note_overlong_uci(struct gpon_id *id, const char *start, size_t n)
{
	static const char pfx[] = "gpon.identity.";
	char key[64];
	int field;

	if (n < sizeof(pfx) - 1 || strncmp(start, pfx, sizeof(pfx) - 1) != 0) {
		id_log(LOG_WARNING, "ignoring invalid UCI line");
		return;
	}
	if (line_key(start + sizeof(pfx) - 1, n - (sizeof(pfx) - 1), key, sizeof(key)) != 0) {
		id_log(LOG_WARNING, "ignoring invalid UCI line");
		return;
	}
	field = field_by_name(key);
	if (field < 0) {
		id_log(LOG_WARNING, "ignoring invalid UCI line");
		return;
	}
	id->ignored[field] = 1;
	id_log(LOG_WARNING, "ignoring invalid UCI %s", id_field_name((enum id_field)field));
}

static void on_uci_line(void *ud, const char *line)
{
	apply_uci_line(ud, line);
}

static void on_uci_over(void *ud, const char *start, size_t n)
{
	note_overlong_uci(ud, start, n);
}

void id_apply_uci_text(struct gpon_id *id, const char *uci_show)
{
	walk_text(uci_show, on_uci_line, on_uci_over, id);
}

int id_apply_uci_stream(struct gpon_id *id, FILE *fp)
{
	return foreach_stream_line(fp, on_uci_line, on_uci_over, id);
}

struct outb {
	char *p;
	size_t n;
	size_t cap;
	int err;
};

static void bapp(struct outb *b, const char *s)
{
	size_t n;

	if (!s || b->err)
		return;
	n = strlen(s);
	if (b->n + n + 1 > b->cap) {
		b->err = 1;
		return;
	}
	memcpy(b->p + b->n, s, n + 1);
	b->n += n;
}

static void bapp_json_str(struct outb *b, const char *s)
{
	bapp(b, "\"");
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		char tmp[8];

		if (c == '"' || c == '\\') {
			tmp[0] = '\\';
			tmp[1] = (char)c;
			tmp[2] = '\0';
			bapp(b, tmp);
		} else if (c < 0x20) {
			snprintf(tmp, sizeof(tmp), "\\u%04x", c);
			bapp(b, tmp);
		} else {
			tmp[0] = (char)c;
			tmp[1] = '\0';
			bapp(b, tmp);
		}
	}
	bapp(b, "\"");
}

/* Without a vendor_id (factory or UCI), the vendor is the first 4 characters
 * of the serial, as commercial ONTs do (ABCD12345678 -> ABCD). */
void id_derive_vendor(struct gpon_id *id)
{
	struct id_value *v = &id->v[ID_VENDOR_ID];

	if (v->present || !id->v[ID_SERIAL].present)
		return;
	memcpy(v->text, id->v[ID_SERIAL].text, 4);
	v->text[4] = '\0';
	v->present = 1;
	v->source = id->v[ID_SERIAL].source;
}

int id_render_file(const struct gpon_id *id, char *buf, size_t buf_sz)
{
	struct outb b = { buf, 0, buf_sz, 0 };
	int i;

	if (!buf || buf_sz == 0)
		return -1;
	buf[0] = '\0';
	for (i = 0; i < ID_FIELD_COUNT; i++) {
		if (!id->v[i].present)
			continue;
		bapp(&b, field_names[i]);
		bapp(&b, "=");
		bapp(&b, id->v[i].text);
		bapp(&b, "\n");
	}
	return b.err ? -1 : 0;
}

int id_render_json(const struct gpon_id *id, char *buf, size_t buf_sz)
{
	struct outb b = { buf, 0, buf_sz, 0 };
	int i;
	int first;

	if (!buf || buf_sz == 0)
		return -1;
	buf[0] = '\0';
	bapp(&b, "{\n");
	for (i = 0; i < ID_FIELD_COUNT; i++) {
		bapp(&b, "  \"");
		bapp(&b, field_names[i]);
		bapp(&b, "\": ");
		if (!id->v[i].present)
			bapp(&b, "\"\"");
		else if (i == ID_PLOAM_PASSWORD || i == ID_REGISTRATION_ID)
			bapp(&b, "\"********\"");
		else
			bapp_json_str(&b, id->v[i].text);
		bapp(&b, ",\n");
	}
	bapp(&b, "  \"source\": {");
	first = 1;
	for (i = 0; i < ID_FIELD_COUNT; i++) {
		if (!id->v[i].present)
			continue;
		if (!first)
			bapp(&b, ",");
		first = 0;
		bapp(&b, "\n    \"");
		bapp(&b, field_names[i]);
		bapp(&b, "\": \"");
		bapp(&b, id->v[i].source == ID_SRC_UCI ? "uci" : "factory");
		bapp(&b, "\"");
	}
	if (!first)
		bapp(&b, "\n  ");
	bapp(&b, "},\n");
	bapp(&b, "  \"ignored\": [");
	first = 1;
	for (i = 0; i < ID_FIELD_COUNT; i++) {
		if (!id->ignored[i])
			continue;
		if (!first)
			bapp(&b, ", ");
		first = 0;
		bapp(&b, "\"");
		bapp(&b, field_names[i]);
		bapp(&b, "\"");
	}
	bapp(&b, "]\n}\n");
	return b.err ? -1 : 0;
}

int id_render_mac_lines(const struct gpon_id *id, char *buf, size_t buf_sz)
{
	struct outb b = { buf, 0, buf_sz, 0 };

	if (!buf || buf_sz == 0)
		return -1;
	buf[0] = '\0';
	if (id->v[ID_MAC_HOST].present && id->v[ID_MAC_HOST].source == ID_SRC_UCI) {
		bapp(&b, "host=");
		bapp(&b, id->v[ID_MAC_HOST].text);
		bapp(&b, "\n");
	}
	if (id->v[ID_MAC_LCT].present && id->v[ID_MAC_LCT].source == ID_SRC_UCI) {
		bapp(&b, "lct0=");
		bapp(&b, id->v[ID_MAC_LCT].text);
		bapp(&b, "\n");
	}
	return b.err ? -1 : 0;
}

static int file_get(const char *text, const char *key, char *out, size_t out_sz)
{
	size_t klen;
	const char *p;

	out[0] = '\0';
	if (!text)
		return 0;
	klen = strlen(key);
	p = text;
	while (*p) {
		if ((p == text || p[-1] == '\n') &&
		    strncmp(p, key, klen) == 0 && p[klen] == '=') {
			size_t n = 0;

			p += klen + 1;
			while (p[n] && p[n] != '\n' && n + 1 < out_sz) {
				out[n] = p[n];
				n++;
			}
			out[n] = '\0';
			return 1;
		}
		p++;
	}
	return 0;
}

int id_ranging_notice(const char *old_text, const char *new_text,
		      char *msg, size_t msg_sz)
{
	static const enum id_field keys[] = {
		ID_SERIAL, ID_PLOAM_PASSWORD, ID_REGISTRATION_ID
	};
	char oldv[ID_NORM_MAX];
	char newv[ID_NORM_MAX];
	struct outb b;
	int i;
	int any = 0;

	if (!old_text || old_text[0] == '\0' || !msg || msg_sz == 0)
		return 0;
	msg[0] = '\0';
	b = (struct outb){ msg, 0, msg_sz, 0 };
	bapp(&b, "re-ranging required:");
	for (i = 0; i < 3; i++) {
		int ho = file_get(old_text, field_names[keys[i]], oldv, sizeof(oldv));
		int hn = file_get(new_text ? new_text : "", field_names[keys[i]],
				  newv, sizeof(newv));

		if (ho == hn && strcmp(oldv, newv) == 0)
			continue;
		bapp(&b, " ");
		bapp(&b, field_names[keys[i]]);
		any = 1;
	}
	if (!any || b.err) {
		msg[0] = '\0';
		return 0;
	}
	bapp(&b, " changed; not triggered");
	if (b.err) {
		msg[0] = '\0';
		return 0;
	}
	return 1;
}

static int mkdir_parent(const char *path)
{
	char tmp[512];
	size_t len;
	char *p;

	len = strlen(path);
	if (len == 0 || len >= sizeof(tmp))
		return -1;
	memcpy(tmp, path, len + 1);
	p = strrchr(tmp, '/');
	if (!p)
		return 0;
	*p = '\0';
	if (tmp[0] == '\0')
		return 0;
	for (p = tmp + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
		return -1;
	return 0;
}

static int write_full(int fd, const char *buf, size_t len)
{
	size_t off = 0;

	while (off < len) {
		ssize_t n = write(fd, buf + off, len - off);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		off += (size_t)n;
	}
	return 0;
}

int id_write_file(const char *path, const char *body)
{
	char tmp[512];
	int fd;
	size_t len;
	int rc = -1;

	if (!path || !body)
		return -1;
	if (mkdir_parent(path) != 0)
		return -1;
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid()) >= (int)sizeof(tmp))
		return -1;
	fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	if (fchmod(fd, 0600) != 0)
		goto out;
	len = strlen(body);
	if (write_full(fd, body, len) != 0)
		goto out;
	if (fsync(fd) != 0)
		goto out;
	if (close(fd) != 0) {
		fd = -1;
		goto out;
	}
	fd = -1;
	if (rename(tmp, path) != 0)
		goto out;
	rc = 0;
out:
	if (fd >= 0)
		close(fd);
	if (rc != 0)
		unlink(tmp);
	return rc;
}
