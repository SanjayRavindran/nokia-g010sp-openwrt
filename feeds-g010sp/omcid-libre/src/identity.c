/* SPDX-License-Identifier: GPL-2.0-only */
#include "identity.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define IDENT_MAX_FILE 4096

void identity_wipe(struct identity *id)
{
	volatile uint8_t *p = (volatile uint8_t *)id;
	size_t i;

	for (i = 0; i < sizeof *id; i++)
		p[i] = 0;
}

static int hexval(int c, int lower_only)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (!lower_only && c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int printable(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] > 0x7e)
			return 0;
	return 1;
}

static int parse_serial(const char *v, size_t n, uint8_t out[8])
{
	size_t i;

	if (n != 12)
		return 0;
	for (i = 0; i < 4; i++)
		if (v[i] < 'A' || v[i] > 'Z')
			return 0;
	for (i = 4; i < 12; i += 2) {
		int hi = hexval(v[i], 0);
		int lo = hexval(v[i + 1], 0);

		/* the contract fixes upper case */
		if (hi < 0 || lo < 0 || (v[i] >= 'a') || (v[i + 1] >= 'a'))
			return 0;
		out[4 + (i - 4) / 2] = (uint8_t)((hi << 4) | lo);
	}
	memcpy(out, v, 4);
	return 1;
}

static int parse_password(const char *v, size_t n, uint8_t out[10])
{
	size_t i;

	if (n != 20)
		return 0;
	for (i = 0; i < 20; i += 2) {
		int hi = hexval(v[i], 1);
		int lo = hexval(v[i + 1], 1);

		if (hi < 0 || lo < 0)
			return 0;
		out[i / 2] = (uint8_t)((hi << 4) | lo);
	}
	return 1;
}

static int parse_text(const char *v, size_t n, size_t min, size_t max, char *dst)
{
	if (n < min || n > max || !printable(v, n))
		return 0;
	memcpy(dst, v, n);
	dst[n] = '\0';
	return 1;
}

static int parse_bit(const char *v, size_t n, int *out)
{
	if (n != 1 || (v[0] != '0' && v[0] != '1'))
		return 0;
	*out = v[0] - '0';
	return 1;
}

static void take(struct identity *id, unsigned bit, int ok)
{
	if (ok && !(id->rejected & bit))
		id->have |= bit;
	else
		id->rejected |= bit;
}

/* One key. Repeated: the whole key is rejected (neither the first nor the second). */
static void handle_key(struct identity *id, const char *k, size_t kn, const char *v, size_t vn)
{
	unsigned bit = 0;
	int ok = 0;
	int tmp;

#define IS(name) (kn == sizeof(name) - 1 && memcmp(k, name, kn) == 0)
	if (IS("serial")) {
		bit = IDK_SERIAL;
		ok = parse_serial(v, vn, id->serial);
	} else if (IS("ploam_password")) {
		bit = IDK_PLOAM;
		ok = parse_password(v, vn, id->password);
	} else if (IS("vendor_id")) {
		bit = IDK_VENDOR;
		ok = parse_text(v, vn, 1, 4, id->vendor_id);
	} else if (IS("hw_version")) {
		bit = IDK_HW_VERSION;
		ok = parse_text(v, vn, 1, 14, id->hw_version);
	} else if (IS("equipment_id")) {
		bit = IDK_EQUIPMENT;
		ok = parse_text(v, vn, 1, 20, id->equipment_id);
	} else if (IS("omcc_version")) {
		int hi = vn == 2 ? hexval(v[0], 1) : -1;
		int lo = vn == 2 ? hexval(v[1], 1) : -1;

		bit = IDK_OMCC;
		ok = hi >= 0 && lo >= 0;
		if (ok)
			id->omcc_version = (uint8_t)((hi << 4) | lo);
	} else if (IS("sw_version0")) {
		bit = IDK_SW0;
		ok = parse_text(v, vn, 1, 14, id->sw_version[0]);
	} else if (IS("sw_version1")) {
		bit = IDK_SW1;
		ok = parse_text(v, vn, 1, 14, id->sw_version[1]);
	} else if (IS("sw_active")) {
		bit = IDK_SW_ACTIVE;
		ok = parse_bit(v, vn, &tmp);
		if (ok)
			id->sw_active = tmp;
	} else if (IS("sw_committed")) {
		bit = IDK_SW_COMMITTED;
		ok = parse_bit(v, vn, &tmp);
		if (ok)
			id->sw_committed = tmp;
	} else if (IS("sw_valid0")) {
		bit = IDK_SW_VALID0;
		ok = parse_bit(v, vn, &tmp);
		if (ok)
			id->sw_valid[0] = tmp;
	} else if (IS("sw_valid1")) {
		bit = IDK_SW_VALID1;
		ok = parse_bit(v, vn, &tmp);
		if (ok)
			id->sw_valid[1] = tmp;
	} else {
		return; /* registration_id, mac_*, claves futuras */
	}
#undef IS
	if (id->have & bit) {
		id->have &= ~bit;
		id->rejected |= bit;
		return;
	}
	take(id, bit, ok);
}

int identity_load(const char *path, struct identity *out)
{
	char buf[IDENT_MAX_FILE + 1];
	struct stat st;
	ssize_t got = 0, r = 0;
	size_t pos = 0;
	int fd;

	memset(out, 0, sizeof *out);
	out->sw_active = -1;
	out->sw_committed = -1;
	if (!path)
		return IDENT_ABSENT;
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return errno == ENOENT ? IDENT_ABSENT : IDENT_INVALID;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > IDENT_MAX_FILE) {
		close(fd);
		return IDENT_INVALID;
	}
	while ((size_t)got < IDENT_MAX_FILE) {
		r = read(fd, buf + got, IDENT_MAX_FILE - (size_t)got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		got += r;
	}
	close(fd);
	if (r < 0 || (size_t)got >= IDENT_MAX_FILE || memchr(buf, 0, (size_t)got)) {
		identity_wipe(out);
		out->sw_active = out->sw_committed = -1;
		memset(buf, 0, sizeof buf);
		return IDENT_INVALID;
	}
	out->loose_mode = (st.st_mode & 077) != 0;
	while (pos < (size_t)got) {
		const char *line = buf + pos;
		const char *nl = memchr(line, '\n', (size_t)got - pos);
		size_t len = nl ? (size_t)(nl - line) : (size_t)got - pos;
		const char *eq = memchr(line, '=', len);

		pos += nl ? len + 1 : len;
		if (!eq || eq == line) {
			identity_wipe(out);
			out->sw_active = out->sw_committed = -1;
			memset(buf, 0, sizeof buf);
			return IDENT_INVALID;
		}
		handle_key(out, line, (size_t)(eq - line), eq + 1, len - (size_t)(eq - line) - 1);
	}
	memset(buf, 0, sizeof buf);
	return IDENT_OK;
}

int identity_pon_changed(const struct identity *applied, const struct identity *fresh)
{
	/* A key absent from `fresh` does not overwrite what is programmed. */
	if ((fresh->have & IDK_SERIAL) &&
	    (!(applied->have & IDK_SERIAL) || memcmp(applied->serial, fresh->serial, 8)))
		return 1;
	if ((fresh->have & IDK_PLOAM) &&
	    (!(applied->have & IDK_PLOAM) || memcmp(applied->password, fresh->password, 10)))
		return 1;
	return 0;
}

void identity_merge(struct identity *dst, const struct identity *src)
{
	if (src->have & IDK_SERIAL)
		memcpy(dst->serial, src->serial, sizeof dst->serial);
	if (src->have & IDK_PLOAM)
		memcpy(dst->password, src->password, sizeof dst->password);
	dst->have |= src->have & (IDK_SERIAL | IDK_PLOAM);
}

/*
  * 0x00 padding, like the stock MIB: prod announces ZM\0\0, SFP-P05\0…
  * and GPONSTICK\0…; stick 2's 7.5.3 writes CC4.A\0… and MA5671A-G1\0….
  * The spaces between quotes in other MEs (131, 5, 6, 158) are the literal
  * value from the .ini, not this padding.
  */
static void pad(uint8_t *dst, size_t width, const char *src)
{
	size_t n = strlen(src);

	memset(dst, 0x00, width);
	memcpy(dst, src, n < width ? n : width);
}

int identity_apply_mib(struct omci_mib *m, const struct identity *id)
{
	uint8_t b[OMCI_VALUE_MAX];
	int n = 0;
	unsigned i;

	if (!m || !id)
		return 0;
	if (id->have & IDK_VENDOR) {
		pad(b, 4, id->vendor_id);
		n += omci_mib_set_base_attr(m, 256, 0, 0, b, 4) == 0;
		omci_mib_set_base_attr(m, 6, 0x0180, 4, b, 4);
		omci_mib_set_base_attr(m, 6, 0x0101, 4, b, 4);
	}
	if (id->have & IDK_HW_VERSION) {
		pad(b, 14, id->hw_version);
		n += omci_mib_set_base_attr(m, 256, 0, 1, b, 14) == 0;
	}
	if (id->have & IDK_SERIAL)
		n += omci_mib_set_base_attr(m, 256, 0, 2, id->serial, 8) == 0;
	if (id->have & IDK_EQUIPMENT) {
		pad(b, 20, id->equipment_id);
		n += omci_mib_set_base_attr(m, 257, 0, 0, b, 20) == 0;
	}
	if (id->have & IDK_OMCC)
		n += omci_mib_set_base_attr(m, 257, 0, 1, &id->omcc_version, 1) == 0;
	for (i = 0; i < 2; i++) {
		unsigned kv = i ? IDK_SW1 : IDK_SW0;
		uint8_t one;

		if (id->have & kv) {
			pad(b, 14, id->sw_version[i]);
			n += omci_mib_set_base_attr(m, 7, (uint16_t)i, 0, b, 14) == 0;
		}
		if (id->have & IDK_SW_COMMITTED) {
			one = id->sw_committed == (int)i;
			n += omci_mib_set_base_attr(m, 7, (uint16_t)i, 1, &one, 1) == 0;
		}
		if (id->have & IDK_SW_ACTIVE) {
			one = id->sw_active == (int)i;
			n += omci_mib_set_base_attr(m, 7, (uint16_t)i, 2, &one, 1) == 0;
		}
		if (id->have & (i ? IDK_SW_VALID1 : IDK_SW_VALID0)) {
			one = (uint8_t)id->sw_valid[i];
			n += omci_mib_set_base_attr(m, 7, (uint16_t)i, 3, &one, 1) == 0;
		}
	}
	return n;
}
