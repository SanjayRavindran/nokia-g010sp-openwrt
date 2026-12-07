/* SPDX-License-Identifier: GPL-2.0-only */
/* Same provisioning frames as tests/phase1a.rs and tests/codec_prop.rs.
 * No llama a omci_ioctl_transport_open y no abre /dev/onu0. */
#include "identity.h"
#include "omci.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *g_ini;
static const char *g_bin;
static int g_fails;

static void fail(const char *msg)
{
	fprintf(stderr, "FAIL: %s\n", msg);
	g_fails++;
}

static void failf(const char *fmt, unsigned a, unsigned b)
{
	fprintf(stderr, "FAIL: ");
	fprintf(stderr, fmt, a, b);
	fprintf(stderr, "\n");
	g_fails++;
}

struct logbuf {
	char line[96][180];
	unsigned n;
};

static void log_rec(void *ctx, const char *line)
{
	struct logbuf *log = ctx;

	if (!log || log->n >= 96)
		return;
	snprintf(log->line[log->n], sizeof log->line[0], "%s", line ? line : "");
	log->n++;
}

static int log_has(const struct logbuf *log, const char *needle)
{
	unsigned i;

	for (i = 0; i < log->n; i++) {
		if (strstr(log->line[i], needle))
			return 1;
	}
	return 0;
}

static struct omci_mib *load_ini(void)
{
	struct omci_mib *m;
	char err[256];

	m = omci_mib_new();
	if (!m) {
		fail("out of memory");
		return NULL;
	}
	err[0] = 0;
	if (omci_mib_load_path(m, g_ini, err, sizeof err) != 0) {
		fprintf(stderr, "FAIL: ini: %s\n", err);
		g_fails++;
		omci_mib_free(m);
		return NULL;
	}
	return m;
}

static struct omci_mib *parse_text(const char *text)
{
	struct omci_mib *m;
	char err[256];

	m = omci_mib_new();
	if (!m) {
		fail("out of memory");
		return NULL;
	}
	err[0] = 0;
	if (omci_mib_parse(m, text, err, sizeof err) != 0) {
		fprintf(stderr, "FAIL: parse: %s\n", err);
		g_fails++;
		omci_mib_free(m);
		return NULL;
	}
	return m;
}

static int parse_fails(const char *text)
{
	struct omci_mib *m = omci_mib_new();
	char err[128];
	int rc;

	if (!m)
		return 0;
	rc = omci_mib_parse(m, text, err, sizeof err);
	omci_mib_free(m);
	return rc != 0;
}

static void put_u16(uint8_t *buf, unsigned at, uint16_t v)
{
	omci_put_be16(buf + at, v);
}

static int scalar_eq(const struct omci_mib *m, uint16_t cls, uint16_t me, unsigned idx,
		     const uint8_t *exp, size_t n)
{
	size_t len = 0;
	const uint8_t *got = omci_mib_scalar(m, cls, me, idx, &len);

	if (!got || len < n)
		return 0;
	return memcmp(got, exp, n) == 0;
}

static struct omci_frame call(struct omci_mib *m, uint16_t tci, uint8_t action,
			      uint16_t class_id, uint16_t instance,
			      const uint8_t contents[OMCI_CONTENTS_LEN], struct logbuf *log)
{
	struct omci_frame req;
	struct omci_frame out;
	struct omci_sink sink;
	uint8_t raw[OMCI_FRAME_LEN];
	uint8_t resp[OMCI_FRAME_LEN];

	memset(&req, 0, sizeof req);
	memset(&out, 0, sizeof out);
	req.tci = tci;
	req.message_type = (uint8_t)(action | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = class_id;
	req.instance = instance;
	memcpy(req.contents, contents, OMCI_CONTENTS_LEN);
	omci_encode(&req, &omci_passthrough, raw);
	sink.record = log_rec;
	sink.ctx = log;
	if (!omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, resp)) {
		fail("se esperaba respuesta");
		return out;
	}
	if (omci_be32(resp + 40) != OMCI_BASELINE_LENGTH ||
	    resp[44] || resp[45] || resp[46] || resp[47])
		fail("response trailer");
	if (!omci_decode(resp, sizeof resp, &out)) {
		fail("respuesta no baseline");
		return out;
	}
	if (out.tci != tci || out.class_id != class_id || out.instance != instance ||
	    out.device_id != OMCI_DEVICE_BASELINE)
		fail("eco de TCI/clase/instancia");
	if ((out.message_type & OMCI_AK) == 0 || (out.message_type & OMCI_AR) != 0 ||
	    (out.message_type & OMCI_DB) != 0 || omci_action(out.message_type) != action)
		fail("tipo de respuesta");
	return out;
}

static unsigned count_data_lines(const char *path)
{
	FILE *fp = fopen(path, "r");
	char line[1024];
	unsigned n = 0;

	if (!fp)
		return 0;
	while (fgets(line, sizeof line, fp)) {
		char *p = line;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#')
			continue;
		n++;
	}
	fclose(fp);
	return n;
}

static void test_ini_load(void)
{
	struct omci_mib *m;
	const uint8_t *s;
	size_t len = 0;
	static const uint8_t serial[] = "00000000";

	if (count_data_lines(g_ini) != 110)
		failf("data lines %u (expected %u)", count_data_lines(g_ini), 110);
	m = load_ini();
	if (!m)
		return;
	if (omci_mib_len(m) != 110)
		failf("instancias %u (se esperaban %u)", (unsigned)omci_mib_len(m), 110);
	if (!scalar_eq(m, 256, 0, 2, serial, sizeof serial - 1))
		fail("serial ONU-G no es ASCII 00000000");
	s = omci_mib_scalar(m, 256, 0, 0, &len);
	if (!s || len < 2 || s[0] != 'Z' || s[1] != 'M')
		fail("vendor ONU-G");
	s = omci_mib_scalar(m, 65530, 0, 1, &len);
	if (!s) {
		fail("LOID attr 1");
	} else {
		size_t i;
		for (i = 0; i < len; i++) {
			if (s[i] != 0)
				fail("LOID attr 1 is not zero");
		}
	}
	if (!scalar_eq(m, 257, 0, 2, (const uint8_t[]){0x00, 0xcc}, 2))
		fail("ONU2-G product code");
	if (!scalar_eq(m, 257, 0, 8, (const uint8_t[]){0x00, 0x40}, 2))
		fail("ONU2-G total GEM");
	if (!scalar_eq(m, 257, 0, 12, (const uint8_t[]){0x00, 0x18}, 2))
		fail("ONU2-G QoS flexibility");
	if (!scalar_eq(m, 6, 0x0101, 1, (const uint8_t[]){1}, 1))
		fail("circuit pack UNI no anuncia 1 puerto");
	if (omci_mib_contains(m, 47, 259))
		fail("47/259 must not be in the MIB");
	if (omci_mib_voice_noted(m))
		fail("the load does not record the voice port");
	if (!omci_classes_consistent())
		fail("tabla de clases inconsistente");
	omci_mib_free(m);
}

/* Copies the real bytes of a MIB upload next (without the padding to 26). */
static size_t append_upload_rec(const struct omci_class *cl, const uint8_t rec[OMCI_CONTENTS_LEN],
				uint8_t *dst, size_t n, size_t cap)
{
	uint16_t mask = omci_be16(rec + 4);
	unsigned off = 6;
	unsigned i;

	for (i = 0; i < cl->n_attrs; i++) {
		uint8_t sz = cl->attrs[i].size;

		if ((mask & omci_mask_bit(i)) == 0)
			continue;
		if ((size_t)off + sz > OMCI_CONTENTS_LEN || n + sz > cap)
			return (size_t)-1;
		memcpy(dst + n, rec + off, sz);
		n += sz;
		off += sz;
	}
	return n;
}

/* What the OLT reads in the upload, not only what is stored in the scalar. */
/* Applies an identity file and returns how many attributes it wrote.
 * -1 if the file could not be loaded. */
static int apply_id_text(struct omci_mib *m, const char *body)
{
	char path[] = "/tmp/omcid-id-XXXXXX";
	struct identity id;
	int fd;
	int n;

	fd = mkstemp(path);
	if (fd < 0)
		return -1;
	if (write(fd, body, strlen(body)) != (ssize_t)strlen(body)) {
		close(fd);
		unlink(path);
		return -1;
	}
	close(fd);
	if (identity_load(path, &id) != IDENT_OK) {
		unlink(path);
		identity_wipe(&id);
		return -1;
	}
	unlink(path);
	n = identity_apply_mib(m, &id);
	identity_wipe(&id);
	return n;
}

static int get_byte(struct omci_mib *m, uint16_t cls, uint16_t me, unsigned idx, uint8_t *out)
{
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[OMCI_CONTENTS_LEN];

	memset(&log, 0, sizeof log);
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(idx));
	rsp = call(m, 1, OMCI_MT_GET, cls, me, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		return 0;
	*out = rsp.contents[3];
	return 1;
}

/* is_valid (ME 7, attribute 4) comes from sw_valid0/1. Without the key it stays 0,
 * even if the image is active. It survives a MIB reset. */
static void test_sw_valid(void)
{
	struct omci_mib *m = load_ini();
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[OMCI_CONTENTS_LEN];
	uint8_t one = 1;
	uint8_t zero = 0;
	uint8_t got = 0xff;

	if (!m)
		return;
	if (apply_id_text(m, "sw_active=1\nsw_committed=0\n") < 0)
		fail("identidad sin sw_valid");
	if (!scalar_eq(m, 7, 0, 3, &zero, 1) || !scalar_eq(m, 7, 1, 3, &zero, 1))
		fail("is_valid is not inferred from is active");
	if (apply_id_text(m, "sw_valid0=1\nsw_valid1=0\n") < 0)
		fail("identidad con sw_valid");
	if (!scalar_eq(m, 7, 0, 3, &one, 1))
		fail("ME 7/0 is_valid no publica sw_valid0");
	if (!scalar_eq(m, 7, 1, 3, &zero, 1))
		fail("ME 7/1 is_valid no publica sw_valid1");
	if (!get_byte(m, 7, 0, 3, &got) || got != 1)
		fail("Get is_valid of image 0");
	if (!get_byte(m, 7, 1, 3, &got) || got != 0)
		fail("Get is_valid of image 1");
	memset(&log, 0, sizeof log);
	memset(contents, 0, sizeof contents);
	rsp = call(m, 1, OMCI_MT_MIB_RESET, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("mib reset tras is_valid");
	if (!scalar_eq(m, 7, 0, 3, &one, 1) || !scalar_eq(m, 7, 1, 3, &zero, 1))
		fail("is_valid no sobrevive al MIB reset");
	if (apply_id_text(m, "sw_valid0=1\nsw_valid1=1\n") < 0)
		fail("both images valid");
	if (apply_id_text(m, "sw_valid0=0\n") < 0)
		fail("solo sw_valid0");
	if (!scalar_eq(m, 7, 0, 3, &zero, 1) || !scalar_eq(m, 7, 1, 3, &one, 1))
		fail("una clave ausente no pisa is_valid");
	if (apply_id_text(m, "sw_valid0=1\n") < 0)
		fail("reponer sw_valid0");
	if (apply_id_text(m, "sw_valid0=2\n") < 0)
		fail("invalid sw_valid");
	if (!scalar_eq(m, 7, 0, 3, &one, 1) || !scalar_eq(m, 7, 1, 3, &one, 1))
		fail("an invalid sw_valid does not overwrite the previous value");
	omci_mib_free(m);
}

static void test_upload_capability(void)
{
	struct omci_mib *m = load_ini();
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[OMCI_CONTENTS_LEN];
	uint8_t onu2[64];
	uint8_t pack[64];
	size_t onu2_n = 0;
	size_t pack_n = 0;
	unsigned count, seq;
	const struct omci_class *sched;
	const struct omci_class *tcont;
	int saw_onu2 = 0;
	int saw_pack = 0;

	if (!m)
		return;
	sched = omci_class_by_id(278);
	tcont = omci_class_by_id(262);
	if (!sched || sched->n_attrs < 3 || !(sched->attrs[2].flags & OMCI_F_W) || !tcont ||
	    tcont->n_attrs < 3 || !(tcont->attrs[2].flags & OMCI_F_W))
		fail("scheduler or T-CONT policy is not RW");
	memset(&log, 0, sizeof log);
	memset(contents, 0, sizeof contents);
	rsp = call(m, 0x257, OMCI_MT_MIB_UPLOAD, 2, 0, contents, &log);
	count = omci_be16(rsp.contents);
	for (seq = 0; seq < count; seq++) {
		uint16_t class_id, me_id;
		const struct omci_class *cl;
		uint8_t *buf;
		size_t cap;
		size_t *np;
		size_t got;

		memset(contents, 0, sizeof contents);
		put_u16(contents, 0, (uint16_t)seq);
		rsp = call(m, 0x257, OMCI_MT_MIB_UPLOAD_NEXT, 2, 0, contents, &log);
		class_id = omci_be16(rsp.contents);
		me_id = omci_be16(rsp.contents + 2);
		if (class_id == 257 && me_id == 0) {
			cl = omci_class_by_id(257);
			buf = onu2;
			cap = sizeof onu2;
			np = &onu2_n;
			saw_onu2 = 1;
		} else if (class_id == 6 && me_id == 0x0101) {
			cl = omci_class_by_id(6);
			buf = pack;
			cap = sizeof pack;
			np = &pack_n;
			saw_pack = 1;
		} else {
			continue;
		}
		got = append_upload_rec(cl, rsp.contents, buf, *np, cap);
		if (got == (size_t)-1)
			fail("upload de capacidad truncado");
		else
			*np = got;
	}
	if (!saw_onu2 || onu2_n < 40 || memcmp(onu2 + 21, (const uint8_t[]){0x00, 0xcc}, 2) != 0 ||
	    memcmp(onu2 + 29, (const uint8_t[]){0x00, 0x40}, 2) != 0 ||
	    memcmp(onu2 + 38, (const uint8_t[]){0x00, 0x18}, 2) != 0)
		fail("the ONU2-G upload lacks the stock product/GEM/QoS");
	if (!saw_pack || pack_n < 2 || pack[1] != 1)
		fail("the UNI circuit pack upload does not say 1 port");
	omci_mib_free(m);
}

static void test_parser(void)
{
	struct omci_mib *m;
	uint8_t eight = 8;
	uint8_t vendor[4] = {0x5A, 0x4D, 0x00, 0x00};
	static const uint8_t serial[] = "00000000";

	if (!parse_fails("2 0 0\n2 0 1\n"))
		fail("duplicado aceptado");
	if (!parse_fails("150 0 0\n"))
		fail("clase desconocida aceptada");
	if (!parse_fails("2 0 256\n"))
		fail("entero que does not fit aceptado");
	if (!parse_fails("2 0 0 1\n"))
		fail("extra token accepted");
	if (!parse_fails("2 0 08\n"))
		fail("octal con 8 aceptado");
	m = parse_text("2 0 010\n");
	if (m) {
		if (!scalar_eq(m, 2, 0, 0, &eight, 1))
			fail("010 no es 8");
		omci_mib_free(m);
	}
	m = parse_text("256 0 0x5A4D0000\n");
	if (m) {
		if (!scalar_eq(m, 256, 0, 0, vendor, 4))
			fail("0x exacto");
		omci_mib_free(m);
	}
	m = parse_text("256 0 ZM\\0\\0 SFP 00000000\n");
	if (m) {
		if (!scalar_eq(m, 256, 0, 2, serial, 8))
			fail("serial escapado");
		omci_mib_free(m);
	}
}

static void snapshot(const struct omci_mib *m, uint16_t *cls, uint16_t *me, size_t *n)
{
	size_t i;

	*n = omci_mib_len(m);
	for (i = 0; i < *n; i++) {
		if (!omci_mib_at(m, i, &cls[i], &me[i]))
			fail("at");
	}
}

static void test_reset_upload_create(void)
{
	struct omci_mib *m = load_ini();
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[32];
	uint16_t before_c[256], before_m[256];
	uint16_t order_c[256], order_m[256];
	size_t before_n = 0, order_n = 0;
	unsigned count, seq;
	uint8_t q0[32], q1[32];
	int nq = 0;
	uint8_t expected[64];
	size_t elen = 0;
	const struct omci_class *cl;
	unsigned i;
	uint8_t sync = 0xff;

	if (!m)
		return;
	memset(&log, 0, sizeof log);
	snapshot(m, before_c, before_m, &before_n);
	memset(contents, 0, sizeof contents);
	rsp = call(m, 0xABCD, OMCI_MT_MIB_RESET, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("reset");
	if (log.n != 2 || strcmp(log.line[0], OMCI_RESET_LINE) != 0 ||
	    strcmp(log.line[1], OMCI_VOICE_PORT_LINE) != 0)
		fail("log del reset");
	if (omci_mib_contains(m, 47, 259) || !omci_mib_voice_noted(m))
		fail("puerto de voz interno");
	snapshot(m, order_c, order_m, &order_n);
	if (order_n != before_n ||
	    memcmp(order_c, before_c, before_n * sizeof *order_c) != 0 ||
	    memcmp(order_m, before_m, before_n * sizeof *order_m) != 0)
		fail("the reset did not restore the order");
	if (!omci_mib_sync(m, &sync) || sync != 0)
		fail("sync tras reset");

	memset(contents, 0, sizeof contents);
	rsp = call(m, 0x1001, OMCI_MT_MIB_UPLOAD, 2, 0, contents, &log);
	count = omci_be16(rsp.contents);
	if (count < omci_mib_len(m))
		fail("the upload has fewer records than instances");
	order_n = 0;
	for (seq = 0; seq < count; seq++) {
		uint16_t class_id, me_id, mask;

		memset(contents, 0, sizeof contents);
		put_u16(contents, 0, (uint16_t)seq);
		rsp = call(m, 0x1002, OMCI_MT_MIB_UPLOAD_NEXT, 2, 0, contents, &log);
		if (rsp.class_id != 2 || rsp.instance != 0)
			fail("upload-next no responde sobre ONU data");
		class_id = omci_be16(rsp.contents);
		me_id = omci_be16(rsp.contents + 2);
		mask = omci_be16(rsp.contents + 4);
		if (class_id == 0)
			fail("empty record inside the count");
		if (order_n == 0 || order_c[order_n - 1] != class_id || order_m[order_n - 1] != me_id) {
			if (order_n < 256) {
				order_c[order_n] = class_id;
				order_m[order_n] = me_id;
				order_n++;
			}
		}
		if (class_id == 277 && me_id == 0x0080 && nq < 2) {
			if (nq == 0)
				memcpy(q0, rsp.contents, 32);
			else
				memcpy(q1, rsp.contents, 32);
			nq++;
		}
		if (class_id == 11 && me_id == 0x0101) {
			cl = omci_class_by_id(11);
			for (i = 0; cl && i < cl->n_attrs; i++) {
				if ((cl->attrs[i].flags & OMCI_F_NOUP) && (mask & omci_mask_bit(i)))
					fail("class 11 F_NOUP was uploaded");
			}
		}
		if (class_id == 347) {
			cl = omci_class_by_id(347);
			for (i = 0; cl && i < cl->n_attrs; i++) {
				if (cl->attrs[i].kind == OMCI_KIND_TABLE && (mask & omci_mask_bit(i)))
					fail("table 347 was uploaded");
			}
		}
	}
	snapshot(m, before_c, before_m, &before_n);
	if (order_n != before_n ||
	    memcmp(order_c, before_c, before_n * sizeof *order_c) != 0 ||
	    memcmp(order_m, before_m, before_n * sizeof *order_m) != 0)
		fail("the upload order is not the MIB order");
	cl = omci_class_by_id(277);
	for (i = 0; cl && i < cl->n_attrs; i++) {
		size_t len = 0;
		const uint8_t *sc;

		if (!omci_attr_uploadable(&cl->attrs[i]))
			continue;
		sc = omci_mib_scalar(m, 277, 0x0080, i, &len);
		if (!sc || elen + len > sizeof expected)
			fail("277 uploadable");
		else {
			memcpy(expected + elen, sc, len);
			elen += len;
		}
	}
	if (elen != 38 || nq != 2)
		failf("277/0x0080 registros %u bytes %u", nq, (unsigned)elen);
	else if (memcmp(q0 + 6, expected, 26) != 0 || memcmp(q1 + 6, expected + 26, 12) != 0)
		fail("corte de 277/0x0080");
	else {
		unsigned z;
		for (z = 18; z < 32; z++) {
			if (q1[z] != 0)
				fail("padding of the second 277 frame");
		}
	}

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, (uint16_t)count);
	rsp = call(m, 7, OMCI_MT_MIB_UPLOAD_NEXT, 2, 0, contents, &log);
	if (memcmp(rsp.contents, (uint8_t[32]){0}, 32) != 0)
		fail("upload-next pasado el final");
	memset(contents, 0, sizeof contents);
	rsp = call(m, 1, OMCI_MT_MIB_UPLOAD, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PROCESSING)
		fail("upload de otra clase");
	rsp = call(m, 1, OMCI_MT_MIB_UPLOAD, 150, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_ME)
		fail("upload de clase desconocida");

	memset(contents, 0, sizeof contents);
	contents[0] = 1;
	contents[1] = 1;
	contents[2] = 1;
	put_u16(contents, 3, 0xFFFF);
	rsp = call(m, 0x45, OMCI_MT_CREATE, 45, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("create bridge");
	if (log.n == 0 || strcmp(log.line[log.n - 1], "would apply ONU_GPE_BRIDGE_TABLE") != 0)
		fail("log bridge");
	if (!omci_mib_sync(m, &sync) || sync == 0)
		fail("sync tras create");
	rsp = call(m, 0x45, OMCI_MT_CREATE, 45, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_INSTANCE_EXISTS)
		fail("create duplicado");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, 276);
	put_u16(contents, 2, 0x8000);
	contents[4] = 3;
	rsp = call(m, 0x10, OMCI_MT_CREATE, 268, 276, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !log_has(&log, "FIO_GPE_GEM_PORT_ADD/SET/DELETE"))
		fail("create GEM");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, 0xFFFF);
	contents[2] = 5;
	put_u16(contents, 3, 258);
	rsp = call(m, 0x11, OMCI_MT_CREATE, 266, 276, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !log_has(&log, "GEM IW"))
		fail("create GEM IW");

	memset(contents, 0, sizeof contents);
	rsp = call(m, 0x12, OMCI_MT_CREATE, 277, 0x0099, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("create cola");
	if (log.n == 0 ||
	    strcmp(log.line[log.n - 1], "would apply FIO_GPE_EGRESS_QUEUE / SCHEDULER") != 0)
		fail("log cola");
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	put_u16(contents, 2, 0x1234);
	rsp = call(m, 0x13, OMCI_MT_SET, 277, 0x0099, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("set cola");
	{
		uint8_t exp[2] = {0x12, 0x34};
		if (!scalar_eq(m, 277, 0x0099, 2, exp, 2))
			fail("queue value");
	}
	memset(contents, 0, sizeof contents);
	rsp = call(m, 0x14, OMCI_MT_DELETE, 277, 0x0099, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || omci_mib_contains(m, 277, 0x0099))
		fail("delete cola");
	if (log.n == 0 || strcmp(log.line[log.n - 1],
				 "would apply FIO_GPE_EGRESS_QUEUE / SCHEDULER (borrar)") != 0)
		fail("log delete cola");
	rsp = call(m, 0x15, OMCI_MT_DELETE, 277, 0x0080, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PROCESSING || !omci_mib_contains(m, 277, 0x0080))
		fail("delete de baseline");
	rsp = call(m, 1, OMCI_MT_CREATE, 6, 9, contents, &log);
	if (rsp.contents[0] != OMCI_RC_NOT_SUPPORTED)
		fail("circuit pack no se crea");
	rsp = call(m, 1, OMCI_MT_CREATE, 277, 0x0080, contents, &log);
	if (rsp.contents[0] != OMCI_RC_INSTANCE_EXISTS)
		fail("cola baseline duplicada");
	omci_mib_free(m);
}

static void test_attrs(void)
{
	static const char *text =
		"2 0 0\n"
		"268 9 0x0100 0x8000 3 0 0 0xAB 0x0087 0xCD 0 1\n"
		"47 257 1 1 3 257 0 0 0 0 0 0 0\n"
		"171 61953 2 0 1\n"
		"134 0\n347 1\n7 0\n256 0\n"
		"262 32768 0x00ff 1 1\n263 0\n133 0\n336 0\n158 0\n148 1\n";
	struct omci_mib *m = parse_text(text);
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[32];
	unsigned count, seq;
	uint16_t mask_268 = 0;
	uint8_t row_a[16] = {0x11, 0x11, 0x11, 0x11, 0x22, 0x22, 0x22, 0x22,
			     0x33, 0x33, 0x33, 0x33, 0x44, 0x44, 0x44, 0x44};
	uint8_t row_b[16] = {0x11, 0x11, 0x11, 0x11, 0x22, 0x22, 0x22, 0x22,
			     9, 9, 9, 9, 9, 9, 9, 9};
	uint8_t table[64];
	int tlen;
	int which;

	if (!m)
		return;
	memset(&log, 0, sizeof log);
	memset(contents, 0, sizeof contents);
	rsp = call(m, 1, OMCI_MT_MIB_UPLOAD, 2, 0, contents, &log);
	count = omci_be16(rsp.contents);
	for (seq = 0; seq < count; seq++) {
		memset(contents, 0, sizeof contents);
		put_u16(contents, 0, (uint16_t)seq);
		rsp = call(m, 1, OMCI_MT_MIB_UPLOAD_NEXT, 2, 0, contents, &log);
		if (omci_be16(rsp.contents) == 268)
			mask_268 = (uint16_t)(mask_268 | omci_be16(rsp.contents + 4));
	}
	if ((mask_268 & omci_mask_bit(5)) || (mask_268 & omci_mask_bit(7)))
		fail("268 attr 6/8 no se suben");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, (uint16_t)(omci_mask_bit(5) | omci_mask_bit(7)));
	rsp = call(m, 2, OMCI_MT_GET, 268, 9, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS ||
	    omci_be16(rsp.contents + 1) != (uint16_t)(omci_mask_bit(5) | omci_mask_bit(7)) ||
	    rsp.contents[3] != 0xAB || rsp.contents[4] != 0xCD)
		fail("get de 268 noup");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, (uint16_t)(omci_mask_bit(5) | omci_mask_bit(9)));
	contents[2] = 0x11;
	contents[3] = 0x02;
	rsp = call(m, 3, OMCI_MT_SET, 268, 9, contents, &log);
	if (rsp.contents[0] != OMCI_RC_ATTRIBUTE_FAILURE ||
	    omci_be16(rsp.contents + 1) != omci_mask_bit(5))
		fail("set NS de 268");
	{
		uint8_t ab = 0xAB, two = 0x02;
		if (!scalar_eq(m, 268, 9, 5, &ab, 1) || !scalar_eq(m, 268, 9, 9, &two, 1))
			fail("268 wrote the NS or not the writable one");
	}

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, (uint16_t)(omci_mask_bit(0) | omci_mask_bit(9)));
	put_u16(contents, 2, 0x0001);
	memcpy(contents + 4, (uint8_t[]){1, 2, 3, 4, 5, 6}, 6);
	rsp = call(m, 4, OMCI_MT_SET, 47, 257, contents, &log);
	if (rsp.contents[0] != OMCI_RC_ATTRIBUTE_FAILURE ||
	    (omci_be16(rsp.contents + 1) & omci_mask_bit(9)) == 0)
		fail("MAC de solo lectura");
	{
		uint8_t tp[2] = {0x00, 0x01};
		uint8_t mac[6] = {0x30, 0, 0, 0, 0, 0};
		if (!scalar_eq(m, 47, 257, 0, tp, 2) || !scalar_eq(m, 47, 257, 9, mac, 6))
			fail("47/257 ended up wrong");
	}

	for (which = 0; which < 2; which++) {
		const uint8_t *row = which ? row_b : row_a;
		memset(contents, 0, sizeof contents);
		put_u16(contents, 0, omci_mask_bit(5));
		memcpy(contents + 2, row, 16);
		rsp = call(m, 5, OMCI_MT_SET, 171, 61953, contents, &log);
		if (rsp.contents[0] != OMCI_RC_SUCCESS)
			fail("set tabla 171");
	}
	tlen = omci_mib_table(m, 171, 61953, 5, table, sizeof table);
	if (tlen != 16 || memcmp(table + 8, row_b + 8, 8) != 0)
		fail("replacement by the first 8");
	if (!log_has(&log, "FIO_GPE_EXT_VLAN_SET"))
		fail("log ext vlan");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(5));
	rsp = call(m, 6, OMCI_MT_GET_NEXT, 171, 61953, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || memcmp(rsp.contents + 3, row_b, 16) != 0)
		fail("get-next of the row");
	put_u16(contents, 2, 1);
	rsp = call(m, 6, OMCI_MT_GET_NEXT, 171, 61953, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PARAMETER)
		fail("get-next pasado el final");
	put_u16(contents, 0, (uint16_t)(omci_mask_bit(5) | omci_mask_bit(0)));
	put_u16(contents, 2, 0);
	rsp = call(m, 6, OMCI_MT_GET_NEXT, 171, 61953, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PARAMETER)
		fail("get-next con dos bits");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(8));
	rsp = call(m, 7, OMCI_MT_GET, 347, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS ||
	    memcmp(rsp.contents + 3, (uint8_t[]){0, 0, 0, 0}, 4) != 0)
		fail("get of an empty table");
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(8));
	rsp = call(m, 7, OMCI_MT_GET_NEXT, 347, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PARAMETER)
		fail("get-next of an empty table");
	omci_mib_free(m);
}

static void test_get_set_and_refusals(void)
{
	struct omci_mib *m = load_ini();
	struct logbuf log;
	struct omci_frame rsp;
	uint8_t contents[32];
	uint8_t sync0 = 0, sync = 0;
	const struct omci_class *cl;
	uint16_t known = 0;
	unsigned i, nolog;
	uint8_t clock[7];
	static const uint8_t secret[] = "SECRETO-NO-LOG";
	static const uint8_t actions[] = {25, 18, 27, 19, 20, 21, 22, 23, 28, 29, 31};

	if (!m)
		return;
	memset(&log, 0, sizeof log);
	if (!omci_mib_sync(m, &sync0))
		fail("sync inicial");
	cl = omci_class_by_id(256);
	for (i = 0; cl && i < cl->n_attrs; i++)
		known = (uint16_t)(known | omci_mask_bit(i));
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, known);
	rsp = call(m, 0xBEEF, OMCI_MT_GET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || omci_be16(rsp.contents + 1) != 0xC000)
		fail("get prefijo de ONU-G");
	{
		size_t len = 0;
		const uint8_t *v = omci_mib_scalar(m, 256, 0, 0, &len);
		if (!v || len < 4 || memcmp(rsp.contents + 3, v, 4) != 0)
			fail("ONU-G get value");
	}
	put_u16(contents, 0, 0xFFFF);
	rsp = call(m, 0xBEEF, OMCI_MT_GET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_ATTRIBUTE_FAILURE)
		fail("get with extra bits");

	nolog = log.n;
	memset(contents, 0, sizeof contents);
	rsp = call(m, 1, OMCI_MT_SET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n != nolog)
		fail("set with an empty mask");
	if (!omci_mib_sync(m, &sync) || sync != sync0)
		fail("the empty mask moved the sync");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, (uint16_t)(omci_mask_bit(0) | omci_mask_bit(2) | omci_mask_bit(3) |
					omci_mask_bit(4)));
	contents[2] = 0x7f;
	rsp = call(m, 1, OMCI_MT_SET, 134, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PARAMETER)
		fail("set truncado");
	{
		uint8_t zero = 0;
		if (!scalar_eq(m, 134, 0, 0, &zero, 1))
			fail("the truncated set wrote");
	}
	if (!omci_mib_sync(m, &sync) || sync != sync0)
		fail("the truncated set moved the sync");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(0));
	rsp = call(m, 1, OMCI_MT_SET, 7, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_NOT_SUPPORTED)
		fail("software image no se escribe");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(0));
	contents[2] = 255;
	rsp = call(m, 1, OMCI_MT_SET, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !omci_mib_sync(m, &sync) || sync != 255)
		fail("explicit set of the sync to 255");
	contents[2] = 0;
	rsp = call(m, 1, OMCI_MT_SET, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !omci_mib_sync(m, &sync) || sync != 0)
		fail("explicit set of the sync to 0");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(0));
	put_u16(contents, 2, 0x8001);
	rsp = call(m, 1, OMCI_MT_SET, 262, 0x8000, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !omci_mib_sync(m, &sync) || sync != 1)
		fail("set alloc-id");
	if (log.n == 0 || strcmp(log.line[log.n - 1], "would apply FIO_GPE_TCONT_SET") != 0)
		fail("log tcont");
	nolog = log.n;
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	contents[2] = 1;
	rsp = call(m, 1, OMCI_MT_SET, 262, 0x8000, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("set T-CONT policy");
	{
		unsigned i;
		int saw = 0;

		for (i = nolog; i < log.n; i++) {
			if (strstr(log.line[i], "FIO_GPE_TCONT_SET"))
				fail("the T-CONT policy must not program the alloc-id");
			if (strstr(log.line[i], "T-CONT policy") &&
			    strstr(log.line[i], "the GPE does not apply it"))
				saw = 1;
		}
		if (!saw)
			fail("T-CONT policy warning");
	}
	{
		uint8_t pol = 1;

		if (!scalar_eq(m, 262, 0x8000, 2, &pol, 1))
			fail("the T-CONT policy was not stored");
	}
	if (!omci_mib_sync(m, &sync) || sync != 2)
		fail("sync tras policy");
	nolog = log.n;
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	contents[2] = 2;
	rsp = call(m, 1, OMCI_MT_SET, 278, 0xff00, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("set scheduler policy");
	{
		unsigned i;
		int saw = 0;

		for (i = nolog; i < log.n; i++) {
			if (strstr(log.line[i], "scheduler policy") &&
			    strstr(log.line[i], "the GPE does not apply it"))
				saw = 1;
		}
		if (!saw)
			fail("scheduler policy warning");
	}
	{
		uint8_t pol = 2;

		if (!scalar_eq(m, 278, 0xff00, 2, &pol, 1))
			fail("the scheduler policy was not stored");
	}
	nolog = log.n;
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(3));
	contents[2] = 1;
	rsp = call(m, 1, OMCI_MT_SET, 278, 0xff00, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("set peso de scheduler");
	{
		unsigned i;

		for (i = nolog; i < log.n; i++) {
			if (strstr(log.line[i], "policy del"))
				fail("the scheduler weight is not the policy");
		}
	}

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(6));
	contents[2] = 1;
	rsp = call(m, 1, OMCI_MT_SET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1],
		   "ONU-G admin changed in the MIB; TX is left alone (PORT-TODO: GTC disable not identified)") !=
		    0)
		fail("admin ONU-G");
	nolog = log.n;
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(5));
	contents[2] = 1;
	rsp = call(m, 1, OMCI_MT_SET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n != nolog)
		fail("ONU-G battery must not log");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	put_u16(contents, 2, 1);
	rsp = call(m, 1, OMCI_MT_SET, 263, 0x8001, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1], "stored; the laser is not changed") != 0)
		fail("ANI-G");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(1));
	put_u16(contents, 2, 1);
	rsp = call(m, 1, OMCI_MT_SET, 133, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1], "laser mode not changed") != 0)
		fail("power shedding");
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(1));
	contents[2] = 1;
	rsp = call(m, 1, OMCI_MT_SET, 336, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1], "laser mode not changed") != 0)
		fail("dynamic power");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(1));
	memcpy(contents + 2, "help", 4);
	rsp = call(m, 1, OMCI_MT_SET, 158, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1], "would apply debug (not executed)") != 0)
		fail("debug");
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(1));
	rsp = call(m, 1, OMCI_MT_GET, 158, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_ATTRIBUTE_FAILURE)
		fail("the debug command is not read");

	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	memcpy(contents + 2, secret, sizeof secret - 1);
	rsp = call(m, 1, OMCI_MT_SET, 148, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_INSTANCE)
		fail("148/1 is not in the baseline");
	memset(contents, 0, sizeof contents);
	contents[0] = 1;
	rsp = call(m, 1, OMCI_MT_CREATE, 148, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || log.n == 0 ||
	    strcmp(log.line[log.n - 1], "store only; GPE not applied") != 0)
		fail("create 148");
	memset(contents, 0, sizeof contents);
	put_u16(contents, 0, omci_mask_bit(2));
	memcpy(contents + 2, secret, sizeof secret - 1);
	rsp = call(m, 1, OMCI_MT_SET, 148, 1, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("set 148");
	if (log_has(&log, "SECRETO-NO-LOG"))
		fail("the secret reached the log");
	if (!scalar_eq(m, 148, 1, 2, secret, sizeof secret - 1))
		fail("the secret was not stored");

	memset(contents, 0, sizeof contents);
	contents[0] = 0x07;
	contents[1] = 0xEA;
	contents[2] = 10;
	contents[3] = 9;
	contents[4] = 12;
	contents[5] = 30;
	rsp = call(m, 0x24, OMCI_MT_SYNC_TIME, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS || !omci_mib_clock(m, clock) ||
	    memcmp(clock, contents, 7) != 0)
		fail("synchronize time");
	if (log.n == 0 || strcmp(log.line[log.n - 1], OMCI_SYNC_LINE) != 0)
		fail("log del reloj");
	rsp = call(m, 1, OMCI_MT_SYNC_TIME, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_NOT_SUPPORTED)
		fail("reloj fuera de ONU-G");
	rsp = call(m, 1, OMCI_MT_SYNC_TIME, 256, 9, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_INSTANCE)
		fail("reloj de instancia ausente");
	if (!omci_mib_clock(m, clock) || memcmp(clock, (uint8_t[]){0x07, 0xEA, 10, 9, 12, 30, 0}, 7) != 0)
		fail("the clock was overwritten");

	for (i = 0; i < sizeof actions; i++) {
		memset(contents, 0, sizeof contents);
		rsp = call(m, 1, actions[i], 256, 0, contents, &log);
		if (rsp.contents[0] != OMCI_RC_NOT_SUPPORTED)
			failf("action %u did not return 2", actions[i], 0);
	}
	memset(contents, 0, sizeof contents);
	rsp = call(m, 1, OMCI_MT_GET_ALL_ALARMS, 256, 0, contents, &log);
	if (rsp.contents[0] != 0 || rsp.contents[1] != 0)
		fail("get all alarms");
	rsp = call(m, 1, OMCI_MT_GET_ALL_ALARMS_NEXT, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PARAMETER)
		fail("alarms next");
	rsp = call(m, 1, OMCI_MT_GET_ALL_ALARMS, 150, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_ME)
		fail("alarms clase");
	rsp = call(m, 1, OMCI_MT_GET_ALL_ALARMS, 256, 9, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_INSTANCE)
		fail("alarms instancia");

	if (!omci_mib_clock(m, clock))
		fail("reloj antes del segundo reset");
	log.n = 0;
	memset(contents, 0, sizeof contents);
	rsp = call(m, 9, OMCI_MT_MIB_RESET, 2, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_SUCCESS)
		fail("segundo reset");
	if (log.n != 2 || strcmp(log.line[0], OMCI_RESET_LINE) != 0 ||
	    strcmp(log.line[1], OMCI_VOICE_PORT_LINE) != 0)
		fail("log del segundo reset");
	if (omci_mib_contains(m, 47, 259) || omci_mib_contains(m, 148, 1))
		fail("the reset left instances created");
	{
		uint8_t kept[7];
		if (!omci_mib_clock(m, kept) || memcmp(kept, clock, 7) != 0)
			fail("the reset deleted the clock");
	}
	if (!omci_mib_sync(m, &sync) || sync != 0)
		fail("sync tras el segundo reset");
	rsp = call(m, 1, OMCI_MT_MIB_RESET, 256, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_PROCESSING)
		fail("reset de otra clase");
	rsp = call(m, 1, OMCI_MT_MIB_RESET, 150, 0, contents, &log);
	if (rsp.contents[0] != OMCI_RC_UNKNOWN_ME)
		fail("reset de clase desconocida");
	omci_mib_free(m);
}

static void test_discard(void)
{
	struct omci_mib *m = load_ini();
	struct logbuf log;
	struct omci_sink sink;
	struct omci_frame req;
	uint8_t raw[OMCI_FRAME_LEN];
	uint8_t resp[OMCI_FRAME_LEN];
	uint8_t bad[OMCI_FRAME_LEN];
	unsigned logged;

	if (!m)
		return;
	memset(&log, 0, sizeof log);
	memset(&req, 0, sizeof req);
	req.tci = 1;
	req.message_type = (uint8_t)(OMCI_MT_MIB_RESET | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = 2;
	omci_encode(&req, &omci_passthrough, raw);
	sink.record = log_rec;
	sink.ctx = &log;
	raw[3] = OMCI_DEVICE_EXTENDED;
	if (omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, resp))
		fail("extended answered");
	raw[3] = 0x01;
	if (omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, resp))
		fail("device 0x01 answered");
	raw[3] = OMCI_DEVICE_BASELINE;
	if (omci_handle_frame(m, raw, 39, &sink, &omci_passthrough, resp))
		fail("short frame answered");
	raw[2] = OMCI_MT_MIB_RESET;
	if (omci_handle_frame(m, raw, sizeof raw, &sink, &omci_passthrough, resp))
		fail("no-AR answered");
	if (log.n != 0)
		fail("a discard logged");
	raw[2] = (uint8_t)(OMCI_MT_MIB_RESET | OMCI_AR | OMCI_DB);
	omci_aal5.seal(raw);
	if (!omci_handle_frame(m, raw, sizeof raw, &sink, &omci_aal5, resp))
		fail("valid AAL5 did not answer");
	if ((resp[2] & OMCI_DB) != 0 || (resp[2] & OMCI_AK) == 0 || !omci_aal5.verify(resp, sizeof resp))
		fail("respuesta AAL5");
	logged = log.n;
	memcpy(bad, resp, sizeof bad);
	bad[47] ^= 0x01;
	if (omci_handle_frame(m, bad, sizeof bad, &sink, &omci_aal5, resp))
		fail("bad CRC answered");
	if (log.n != logged)
		fail("bad CRC logged");
	omci_mib_free(m);
}

static uint8_t xorshift(uint32_t *state)
{
	uint32_t x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	if (x == 0)
		x = 0xA5A5A5A5u;
	*state = x;
	return (uint8_t)x;
}

static void exercise(struct omci_mib *m, uint8_t *raw, size_t len)
{
	struct omci_frame frame;
	uint8_t enc[OMCI_FRAME_LEN];
	uint8_t resp[OMCI_FRAME_LEN];

	if (omci_decode(raw, len, &frame)) {
		omci_encode(&frame, &omci_passthrough, enc);
		omci_encode(&frame, &omci_aal5, enc);
		if (!omci_aal5.verify(enc, sizeof enc))
			fail("sello AAL5 no verifica");
	}
	omci_handle_frame(m, raw, len, NULL, &omci_passthrough, resp);
	omci_handle_frame(m, raw, len, NULL, &omci_aal5, resp);
}

static void test_codec_and_fuzz(void)
{
	uint32_t state = 0x12345678u;
	unsigned i;
	struct omci_mib *m;
	uint8_t mt;

	if (omci_aal5_crc32((const uint8_t *)"123456789", 9) != 0xFC891918u)
		fail("check I.363");
	for (i = 0; i < 2000; i++) {
		uint8_t raw[OMCI_FRAME_LEN];
		uint8_t back[OMCI_FRAME_LEN];
		uint8_t sealed[OMCI_FRAME_LEN];
		struct omci_frame frame;
		unsigned b;

		for (b = 0; b < OMCI_FRAME_LEN; b++)
			raw[b] = xorshift(&state);
		raw[3] = OMCI_DEVICE_BASELINE;
		if (!omci_decode(raw, sizeof raw, &frame)) {
			fail("decode 0x0A");
			return;
		}
		if (frame.tci != omci_be16(raw) || frame.message_type != raw[2] ||
		    frame.class_id != omci_be16(raw + 4) || frame.instance != omci_be16(raw + 6) ||
		    memcmp(frame.contents, raw + 8, 32) != 0)
			fail("campos del codec");
		omci_encode(&frame, &omci_passthrough, back);
		if (memcmp(back, raw, 40) != 0 || omci_be32(back + 40) != 40 ||
		    back[44] || back[45] || back[46] || back[47])
			fail("encode passthrough");
		memcpy(sealed, back, sizeof sealed);
		omci_aal5.seal(sealed);
		if (!omci_aal5.verify(sealed, sizeof sealed))
			fail("verify");
		sealed[44] ^= 0xff;
		if (omci_aal5.verify(sealed, sizeof sealed))
			fail("verify de CRC roto");
		raw[3] = OMCI_DEVICE_EXTENDED;
		if (omci_decode(raw, sizeof raw, &frame))
			fail("extendido decodificado");
		raw[3] = 0x01;
		if (omci_decode(raw, sizeof raw, &frame))
			fail("device 1 decodificado");
		raw[3] = OMCI_DEVICE_BASELINE;
		if (omci_decode(raw, 39, &frame) || !omci_decode(raw, 40, &frame))
			fail("40-byte limit");
	}
	for (mt = 0;; mt++) {
		uint8_t got = omci_response_type(mt);
		if ((got & OMCI_AK) == 0 || (got & OMCI_AR) != 0 || (got & OMCI_DB) != 0 ||
		    (got & OMCI_MT_MASK) != (mt & OMCI_MT_MASK))
			fail("response_type");
		if (mt == 255)
			break;
	}

	m = omci_mib_new();
	if (!m) {
		fail("fuzz sin mib");
		return;
	}
	if (omci_mib_parse(m, "2 0 0\n256 0\n", NULL, 0) != 0)
		fail("fuzz ini");
	for (i = 0; i < 1000000u; i++) {
		uint8_t raw[OMCI_FRAME_LEN];
		unsigned b;
		size_t len;

		for (b = 0; b < OMCI_FRAME_LEN; b++)
			raw[b] = xorshift(&state);
		if (i & 1u)
			raw[3] = OMCI_DEVICE_BASELINE;
		if (i & 2u)
			raw[2] = (uint8_t)(raw[2] | OMCI_AR);
		exercise(m, raw, sizeof raw);
		raw[i % OMCI_FRAME_LEN] ^= 0xff;
		len = i % 49u;
		exercise(m, raw, len);
	}
	omci_mib_free(m);
}

static int run_bin(char *const argv[])
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		execv(argv[0], argv);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) < 0)
		return -1;
	if (!WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}

static void test_cli(void)
{
	char dir[] = "/tmp/omcid-libre-XXXXXX";
	char in_path[128];
	char out_path[128];
	struct omci_frame req;
	uint8_t raw[OMCI_FRAME_LEN];
	FILE *fp;
	uint8_t got[64];
	size_t n;
	char *frames_argv[6];
	char *load_argv[3];
	char *none_argv[2];
	int status;

	if (!mkdtemp(dir)) {
		fail("mkdtemp");
		return;
	}
	snprintf(in_path, sizeof in_path, "%s/in.bin", dir);
	snprintf(out_path, sizeof out_path, "%s/out.bin", dir);
	memset(&req, 0, sizeof req);
	req.tci = 0x42;
	req.message_type = (uint8_t)(OMCI_MT_MIB_RESET | OMCI_AR);
	req.device_id = OMCI_DEVICE_BASELINE;
	req.class_id = 2;
	omci_encode(&req, &omci_passthrough, raw);
	fp = fopen(in_path, "wb");
	if (!fp || fwrite(raw, 1, sizeof raw, fp) != sizeof raw) {
		fail("escribir tramas");
		if (fp)
			fclose(fp);
		return;
	}
	fclose(fp);

	{
		struct omci_mib *m = load_ini();
		struct logbuf log;
		struct omci_sink sink;
		struct omci_transport t;
		uint8_t out[64];
		size_t out_len = 0;

		if (!m)
			return;
		memset(&log, 0, sizeof log);
		omci_mem_transport_init(&t, raw, sizeof raw, out, sizeof out, &out_len);
		sink.record = log_rec;
		sink.ctx = &log;
		if (!t.recv || omci_serve(m, &t, &sink, &omci_passthrough) != 0)
			fail("serve");
		else if (out_len != 48 || out[8] != 0 || log.n == 0 ||
			 strcmp(log.line[0], OMCI_RESET_LINE) != 0)
			fail("memory transport response");
		omci_mem_transport_close(&t);
		omci_mib_free(m);
	}

	frames_argv[0] = (char *)g_bin;
	frames_argv[1] = "--frames";
	frames_argv[2] = in_path;
	frames_argv[3] = out_path;
	frames_argv[4] = (char *)g_ini;
	frames_argv[5] = NULL;
	status = run_bin(frames_argv);
	if (status != 0)
		fail("CLI --frames");
	fp = fopen(out_path, "rb");
	n = fp ? fread(got, 1, sizeof got, fp) : 0;
	if (fp)
		fclose(fp);
	if (n != 48 || got[8] != 0)
		fail("salida de --frames");
	load_argv[0] = (char *)g_bin;
	load_argv[1] = (char *)g_ini;
	load_argv[2] = NULL;
	if (run_bin(load_argv) != 0)
		fail("CLI de solo carga");
	none_argv[0] = (char *)g_bin;
	none_argv[1] = NULL;
	if (run_bin(none_argv) == 0)
		fail("CLI without arguments exited 0");

	if (access("/usr/bin/strace", X_OK) == 0) {
		char cmd[512];
		char trace[128];
		FILE *tf;
		char line[512];
		int saw = 0;

		snprintf(trace, sizeof trace, "%s/trace", dir);
		snprintf(cmd, sizeof cmd,
			 "strace -e trace=openat,open -o '%s' '%s' '%s' >/dev/null 2>&1",
			 trace, g_bin, g_ini);
		if (system(cmd) != 0)
			fail("load strace");
		tf = fopen(trace, "r");
		if (!tf) {
			fail("the trace could not be read");
		} else {
			while (fgets(line, sizeof line, tf)) {
				if (strstr(line, "/dev/onu0") || strstr(line, "/dev/onu\""))
					saw = 1;
			}
			fclose(tf);
			if (saw)
				fail("the test CLI opened /dev/onu0");
		}
	}
	unlink(in_path);
	unlink(out_path);
	rmdir(dir);
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "uso: phase1a <custom.ini> <omcid-libre>\n");
		return 2;
	}
	g_ini = argv[1];
	g_bin = argv[2];
	test_ini_load();
	test_sw_valid();
	test_upload_capability();
	test_parser();
	test_reset_upload_create();
	test_attrs();
	test_get_set_and_refusals();
	test_discard();
	test_codec_and_fuzz();
	test_cli();
	if (g_fails) {
		fprintf(stderr, "%d fallos\n", g_fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
