/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fase 1b-B: arranque, identidad y re-ranging con un hw falso. No abre
 * /dev/onu0 ni toca el láser. Todos los seriales y passwords son ficticios.
 */
#include "init.h"
#include "identity.h"
#include "omci.h"
#include "drv_onu_common_interface.h"
#include "drv_onu_error.h"
#include "drv_onu_gpe_interface.h"
#include "drv_onu_gpe_tables_interface.h"
#include "drv_onu_resource_gpe_tables.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_fails;
static const char *g_ini;
static char g_dir[128];

#define CHECK(cond, msg) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
			g_fails++; \
		} \
	} while (0)

#define CHECK_STR(got, want) \
	do { \
		if (strcmp((got), (want)) != 0) { \
			fprintf(stderr, "FAIL %s:%d:\n  got : %s\n  want: %s\n", __FILE__, __LINE__, \
				(got), (want)); \
			g_fails++; \
		} \
	} while (0)

/* ---------------------------------------------------------------- fake hw */
struct fake {
	char seq[512];
	uint8_t serial[8];
	uint8_t pw[10];
	uint8_t cfg_pw[10];
	struct init_params gtc;
	struct init_params gpe;
	struct init_params ll;
	const char *fail;   /* nombre de la operación que falla */
	const char *fail2;
	int gpe_up;         /* el probe contesta "ya inicializado" */
	int line;
	int state;
	int onu;
	int line_on_calls;  /* line_enable(1) */
	uint32_t lct_uni;
	uint32_t lct_capture;
	int lct_calls;
	int lct_rc; /* si no es 0, lct_setup devuelve este código */
};

static void rec(struct fake *f, const char *op)
{
	if (f->seq[0])
		strncat(f->seq, " ", sizeof f->seq - strlen(f->seq) - 1);
	strncat(f->seq, op, sizeof f->seq - strlen(f->seq) - 1);
}

static int op(void *ctx, const char *name)
{
	struct fake *f = ctx;

	rec(f, name);
	return (f->fail && strcmp(f->fail, name) == 0) ||
	       (f->fail2 && strcmp(f->fail2, name) == 0) ? -1 : 0;
}

static int f_ploam_init(void *c) { return op(c, "ploam_init"); }
static int f_gpe_init(void *c, const struct init_params *p)
{
	struct fake *f = c;

	f->gpe = *p;
	if (!f->fail || strcmp(f->fail, "gpe_init") != 0)
		f->gpe_up = 1;
	return op(c, "gpe_init");
}
static int f_gpe_ll_enable(void *c, const struct init_params *p)
{
	((struct fake *)c)->ll = *p;
	return op(c, "gpe_ll_enable");
}
static int f_lct_setup(void *c, uint32_t uni, uint32_t capture)
{
	struct fake *f = c;

	f->lct_uni = uni;
	f->lct_capture = capture;
	f->lct_calls++;
	if (f->lct_rc) {
		rec(f, "lct_setup");
		return f->lct_rc;
	}
	return op(c, "lct_setup");
}
static int f_gtc_init(void *c, const struct init_params *p)
{
	((struct fake *)c)->gtc = *p;
	return op(c, "gtc_init");
}
static int f_omci(void *c) { return op(c, "omci_enable"); }
static int f_serial(void *c, const uint8_t s[8])
{
	memcpy(((struct fake *)c)->serial, s, 8);
	return op(c, "serial_set");
}
static int f_pw(void *c, const uint8_t p[10])
{
	memcpy(((struct fake *)c)->pw, p, 10);
	return op(c, "password_set");
}
static int f_cfg(void *c, const struct init_params *p, const uint8_t pw[10])
{
	(void)p;
	memcpy(((struct fake *)c)->cfg_pw, pw, 10);
	return op(c, "cfg_set");
}
static int f_line(void *c, int on)
{
	struct fake *f = c;

	if (on)
		f->line_on_calls++;
	f->line = on;
	return op(c, on ? "line_enable(1)" : "line_enable(0)");
}
static int f_line_get(void *c, int *on)
{
	*on = ((struct fake *)c)->line;
	return op(c, "line_get");
}
static int f_state(void *c, int *st)
{
	struct fake *f = c;

	/* el probe del arranque: el driver contesta "GPE not initialised" */
	if (!f->gpe_up) {
		rec(f, "ploam_state");
		return 1;
	}
	*st = f->state;
	return 0;
}
static int f_onu_id(void *c, int *id)
{
	*id = ((struct fake *)c)->onu;
	return 0;
}

static void hw_make(struct onu_hw *hw, struct fake *f)
{
	memset(hw, 0, sizeof *hw);
	hw->ctx = f;
	hw->ploam_init = f_ploam_init;
	hw->gpe_init = f_gpe_init;
	hw->gpe_ll_enable = f_gpe_ll_enable;
	hw->lct_setup = f_lct_setup;
	hw->gtc_init = f_gtc_init;
	hw->omci_enable = f_omci;
	hw->serial_set = f_serial;
	hw->password_set = f_pw;
	hw->cfg_set = f_cfg;
	hw->line_enable = f_line;
	hw->line_get = f_line_get;
	hw->ploam_state = f_state;
	hw->onu_id = f_onu_id;
}

/* ------------------------------------------------------------------- logs */
struct logbuf {
	char all[8192];
};

static void log_rec(void *ctx, const char *line)
{
	struct logbuf *l = ctx;

	strncat(l->all, line, sizeof l->all - strlen(l->all) - 1);
	strncat(l->all, "\n", sizeof l->all - strlen(l->all) - 1);
}

/* ------------------------------------------------------------- utilidades */
static void path_in(char *dst, size_t n, const char *name)
{
	snprintf(dst, n, "%s/%s", g_dir, name);
}

static void put_file(const char *name, const char *body, mode_t mode)
{
	char p[256];
	int fd;

	path_in(p, sizeof p, name);
	unlink(p);
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, mode);
	if (fd < 0 || write(fd, body, strlen(body)) != (ssize_t)strlen(body)) {
		fprintf(stderr, "no se pudo escribir %s\n", p);
		exit(2);
	}
	close(fd);
	chmod(p, mode);
}

static void put_raw(const char *name, const void *body, size_t n)
{
	char p[256];
	int fd;

	path_in(p, sizeof p, name);
	unlink(p);
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || write(fd, body, n) != (ssize_t)n)
		exit(2);
	close(fd);
}

static const char *ID_A =
	"serial=ZZZZDEADBEEF\n"
	"ploam_password=00112233445566778899\n"
	"vendor_id=ZZZZ\n"
	"hw_version=HW-1\n"
	"equipment_id=EXAMPLE-STICK\n"
	"omcc_version=a0\n"
	"sw_version0=IMG0\n"
	"sw_version1=IMG1\n"
	"sw_active=1\n"
	"sw_committed=0\n"
	"mac_host=02:00:00:00:02:10\n"
	"mac_lct=02:00:00:00:00:10\n";

static const char *ID_B =
	"serial=ZZZZ0BADF00D\n"
	"ploam_password=ffeeddccbbaa99887766\n"
	"hw_version=HW-2\n";

static const uint8_t SER_A[8] = { 'Z', 'Z', 'Z', 'Z', 0xDE, 0xAD, 0xBE, 0xEF };
static const uint8_t PW_A[10] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99 };
static const uint8_t SER_B[8] = { 'Z', 'Z', 'Z', 'Z', 0x0B, 0xAD, 0xF0, 0x0D };
/* El resto del array queda en 0: el relleno de identidad es NUL, no 0x20. */
static const uint8_t HW1_NUL[14] = { 'H', 'W', '-', '1' };
static const uint8_t HW2_NUL[14] = { 'H', 'W', '-', '2' };
static const uint8_t HW3_NUL[14] = { 'H', 'W', '-', '3' };
static const uint8_t EQ_NUL[20] = {
	'E', 'X', 'A', 'M', 'P', 'L', 'E', '-', 'S', 'T', 'I', 'C', 'K'
};
static const uint8_t IMG0_NUL[14] = { 'I', 'M', 'G', '0' };
static const uint8_t IMG1_NUL[14] = { 'I', 'M', 'G', '1' };
/* Misma forma que el MIB de prod: ZM, SFP-P05, GPONSTICK, sw de 13 + NUL. */
static const uint8_t VENDOR_ZM[4] = { 'Z', 'M', 0x00, 0x00 };
static const uint8_t VENDOR_Z[4] = { 'Z', 0x00, 0x00, 0x00 };
static const uint8_t HW_SFP[14] = { 'S', 'F', 'P', '-', 'P', '0', '5' };
static const uint8_t EQ_STICK[20] = { 'G', 'P', 'O', 'N', 'S', 'T', 'I', 'C', 'K' };
static const uint8_t SW201[14] = {
	'V', '8', 'R', '0', '1', '7', 'C', '0', '0', 'S', '2', '0', '1'
};
static const uint8_t SW207[14] = {
	'V', '8', 'R', '0', '1', '7', 'C', '0', '0', 'S', '2', '0', '7'
};

struct rig {
	struct fake f;
	struct onu_hw hw;
	struct omci_mib *mib;
	struct omcid d;
	struct omcid_cfg cfg;
	struct logbuf log;
	struct omci_sink sink;
	char idp[256], stp[256], mkp[256];
};

static void rig_open(struct rig *r, int want_line, const char *id_body)
{
	char err[128];

	memset(r, 0, sizeof *r);
	hw_make(&r->hw, &r->f);
	r->mib = omci_mib_new();
	if (!r->mib || omci_mib_load_path(r->mib, g_ini, err, sizeof err) != 0) {
		fprintf(stderr, "no cargó el ini: %s\n", err);
		exit(2);
	}
	path_in(r->idp, sizeof r->idp, "identity");
	path_in(r->stp, sizeof r->stp, "status.json");
	path_in(r->mkp, sizeof r->mkp, "ploam_init");
	unlink(r->idp);
	unlink(r->stp);
	unlink(r->mkp);
	if (id_body)
		put_file("identity", id_body, 0600);
	memset(&r->cfg, 0, sizeof r->cfg);
	init_params_default(&r->cfg.params);
	r->cfg.identity_path = r->idp;
	r->cfg.status_path = r->stp;
	r->cfg.ploam_marker = NULL;
	r->cfg.want_line = want_line;
	r->sink.record = log_rec;
	r->sink.ctx = &r->log;
	omcid_init(&r->d, &r->cfg, &r->hw, r->mib);
}

static void rig_close(struct rig *r)
{
	omcid_stop(&r->d);
	omci_mib_free(r->mib);
}

static const uint8_t *attr(struct rig *r, uint16_t cls, uint16_t me, unsigned idx, size_t *len)
{
	return omci_mib_scalar(r->mib, cls, me, idx, len);
}

static int attr_eq(struct rig *r, uint16_t cls, uint16_t me, unsigned idx, const void *want,
		   size_t n)
{
	size_t len = 0;
	const uint8_t *p = attr(r, cls, me, idx, &len);

	return p && len == n && memcmp(p, want, n) == 0;
}

static void no_secret_leak(const char *what, const char *text)
{
	if (strstr(text, "ZZZZ") || strstr(text, "DEADBEEF") || strstr(text, "00112233") ||
	    strstr(text, "ffeeddcc") || strstr(text, "0BADF00D") || strstr(text, "02:00:00")) {
		fprintf(stderr, "FAIL: %s contiene un dato de identidad\n", what);
		g_fails++;
	}
}

static int slurp(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return (int)n;
}

/* ----------------------------------------------------------- identidad */
static void test_identity_parse(void)
{
	struct identity id;
	char p[256];
	char big[5000];
	const char nul[] = "serial=ZZZZDEADBEEF\0\n";
	int rc;

	path_in(p, sizeof p, "id_t");
	put_file("id_t", ID_A, 0600);
	rc = identity_load(p, &id);
	CHECK(rc == IDENT_OK, "válida: OK");
	CHECK(id.rejected == 0, "válida: nada rechazado");
	CHECK(!id.loose_mode, "0600 no es loose");
	CHECK((id.have & (IDK_SERIAL | IDK_PLOAM | IDK_VENDOR | IDK_HW_VERSION | IDK_EQUIPMENT |
			  IDK_OMCC | IDK_SW0 | IDK_SW1 | IDK_SW_ACTIVE | IDK_SW_COMMITTED)) ==
		  (IDK_SERIAL | IDK_PLOAM | IDK_VENDOR | IDK_HW_VERSION | IDK_EQUIPMENT | IDK_OMCC |
		   IDK_SW0 | IDK_SW1 | IDK_SW_ACTIVE | IDK_SW_COMMITTED),
	      "válida: todas las claves");
	CHECK(memcmp(id.serial, SER_A, 8) == 0, "serial -> 8 bytes del contrato");
	CHECK(memcmp(id.password, PW_A, 10) == 0, "password -> 10 bytes");
	CHECK(id.omcc_version == 0xa0, "omcc a0");
	CHECK(id.sw_active == 1 && id.sw_committed == 0, "sw_active/committed");
	identity_wipe(&id);
	CHECK(id.have == 0 && id.serial[0] == 0 && id.password[3] == 0, "wipe borra");

	CHECK(identity_load("/nonexistent/gpon/identity", &id) == IDENT_ABSENT, "ausente");
	CHECK(id.have == 0, "ausente: sin claves");
	CHECK(identity_load(NULL, &id) == IDENT_ABSENT, "sin ruta = ausente");
	CHECK(identity_load(g_dir, &id) == IDENT_INVALID, "directorio: inválido");

	put_file("id_t", "", 0600);
	CHECK(identity_load(p, &id) == IDENT_OK && id.have == 0, "archivo vacío: OK sin claves");

	put_file("id_t", "serial=ZZZZDEADBEEF\nbasura\n", 0600);
	CHECK(identity_load(p, &id) == IDENT_INVALID, "línea sin '=': inválido");
	CHECK(id.have == 0, "inválido: no deja claves parciales");
	put_file("id_t", "=x\n", 0600);
	CHECK(identity_load(p, &id) == IDENT_INVALID, "clave vacía: inválido");

	put_raw("id_t", nul, sizeof nul - 1);
	CHECK(identity_load(p, &id) == IDENT_INVALID, "NUL embebido: inválido");

	memset(big, 'a', sizeof big - 1);
	big[sizeof big - 1] = 0;
	put_file("id_t", big, 0600);
	CHECK(identity_load(p, &id) == IDENT_INVALID, "archivo enorme: inválido");

	{
		char l[256];

		path_in(l, sizeof l, "id_link");
		unlink(l);
		if (symlink(p, l) == 0)
			CHECK(identity_load(l, &id) == IDENT_INVALID, "symlink: rechazado");
	}

	put_file("id_t", "serial=zzzzDEADBEEF\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_SERIAL) && (id.rejected & IDK_SERIAL), "serial en minúsculas rechazado");
	put_file("id_t", "serial=ZZZZdeadbeef\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_SERIAL), "hex del serial en minúsculas rechazado");
	put_file("id_t", "serial=ZZZZDEADBEE\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_SERIAL), "serial corto rechazado");
	put_file("id_t", "serial=ZZZZDEADBEEG\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_SERIAL), "serial con no-hex rechazado");
	put_file("id_t", "ploam_password=00112233445566778A99\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_PLOAM) && (id.rejected & IDK_PLOAM), "password en mayúsculas rechazado");
	put_file("id_t", "ploam_password=0011\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_PLOAM), "password corto rechazado");
	put_file("id_t", "omcc_version=A0\nsw_active=2\nsw_committed=\nvendor_id=ABCDE\nhw_version=\n"
			 "equipment_id=123456789012345678901\n", 0600);
	identity_load(p, &id);
	CHECK(id.have == 0 && id.rejected == (IDK_OMCC | IDK_SW_ACTIVE | IDK_SW_COMMITTED | IDK_VENDOR |
					       IDK_HW_VERSION | IDK_EQUIPMENT),
	      "valores fuera de rango rechazados uno a uno");
	put_file("id_t", "hw_version=bad\rcr\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_HW_VERSION), "CR en el valor rechazado");
	put_file("id_t", "vendor_id=ZM\n", 0600);
	identity_load(p, &id);
	CHECK((id.have & IDK_VENDOR) && !(id.rejected & IDK_VENDOR) &&
		      strcmp(id.vendor_id, "ZM") == 0,
	      "vendor_id ZM (2 caracteres)");
	put_file("id_t", "vendor_id=Z\n", 0600);
	identity_load(p, &id);
	CHECK((id.have & IDK_VENDOR) && strcmp(id.vendor_id, "Z") == 0,
	      "vendor_id de un carácter");
	put_file("id_t", "vendor_id=\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_VENDOR) && (id.rejected & IDK_VENDOR),
	      "vendor_id vacío rechazado");
	put_file("id_t", "vendor_id=ZZZZ\nvendor_id=YYYY\n", 0600);
	identity_load(p, &id);
	CHECK(!(id.have & IDK_VENDOR) && (id.rejected & IDK_VENDOR), "clave repetida rechazada");
	put_file("id_t", "registration_id=00\nfuture_key=1\nmac_host=zz\nserial=ZZZZDEADBEEF\n", 0600);
	rc = identity_load(p, &id);
	CHECK(rc == IDENT_OK && id.have == IDK_SERIAL && id.rejected == 0,
	      "claves desconocidas, registration_id y mac_* se ignoran");
	put_file("id_t", "hw_version=a=b=c\n", 0600);
	identity_load(p, &id);
	CHECK(strcmp(id.hw_version, "a=b=c") == 0, "el valor se parte en el primer '='");
	put_file("id_t", "serial=ZZZZDEADBEEF", 0600);
	identity_load(p, &id);
	CHECK(id.have == IDK_SERIAL, "última línea sin LF");
	put_file("id_t", "serial=ZZZZDEADBEEF\n", 0644);
	identity_load(p, &id);
	CHECK(id.loose_mode, "0644 se marca loose");
	identity_wipe(&id);
}

/*
 * Forma del MIB de prod: ZM, SFP-P05, GPONSTICK y versiones de 13.
 * testdata/custom.ini ya trae esos tres textos con \0. Si vendor_id corto
 * se rechaza, "Z" no pisa la M de la baseline y el memcmp falla. El
 * relleno 0x20 también falla.
 */
static void test_identity_prod_shape(void)
{
	struct rig r;
	static const char *id =
		"vendor_id=ZM\n"
		"hw_version=SFP-P05\n"
		"equipment_id=GPONSTICK\n"
		"sw_version0=V8R017C00S201\n"
		"sw_version1=V8R017C00S207\n";

	rig_open(&r, 0, id);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "prod: start ok");
	CHECK(attr_eq(&r, 256, 0, 0, VENDOR_ZM, 4), "ME 256 vendor ZM relleno NUL");
	CHECK(attr_eq(&r, 256, 0, 1, HW_SFP, 14), "ME 256 version SFP-P05 relleno NUL");
	CHECK(attr_eq(&r, 257, 0, 0, EQ_STICK, 20), "ME 257 equipment GPONSTICK relleno NUL");
	CHECK(attr_eq(&r, 7, 0, 0, SW201, 14), "ME 7/0 V8R017C00S201 relleno NUL");
	CHECK(attr_eq(&r, 7, 1, 0, SW207, 14), "ME 7/1 V8R017C00S207 relleno NUL");

	put_file("identity", "vendor_id=Z\n", 0600);
	CHECK(omcid_reload(&r.d, &r.sink) == 0, "prod: reload vendor de un carácter");
	CHECK(attr_eq(&r, 256, 0, 0, VENDOR_Z, 4), "ME 256 vendor Z pisa la M de la baseline");
	CHECK(attr_eq(&r, 256, 0, 1, HW_SFP, 14), "el reload de vendor no toca la versión");
	CHECK(attr_eq(&r, 257, 0, 0, EQ_STICK, 20), "el reload de vendor no toca equipment");
	CHECK(attr_eq(&r, 7, 0, 0, SW201, 14), "el reload de vendor no toca SW 0");
	CHECK(attr_eq(&r, 7, 1, 0, SW207, 14), "el reload de vendor no toca SW 1");
	rig_close(&r);
}

/* ------------------------------------------------------------- secuencias */
static void test_start_full(void)
{
	struct rig r;
	size_t len;
	const uint8_t *p;
	char file[512];

	rig_open(&r, 0, ID_A);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init serial_set gtc_init cfg_set gpe_init password_set "
			   "gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(memcmp(r.f.serial, SER_A, 8) == 0, "serial entregado al driver");
	CHECK(memcmp(r.f.pw, PW_A, 10) == 0, "password entregado");
	CHECK(memcmp(r.f.cfg_pw, PW_A, 10) == 0, "cfg lleva el mismo password");
	CHECK(r.f.line_on_calls == 0, "enable=0 no cuenta como line on");
	CHECK(!r.d.line_on && r.d.pon_programmed, "pon programado, línea apagada");
	CHECK(strstr(r.log.all, "init: line NOT enabled") != NULL,
	      "sin --line-enable se loguea que la línea queda apagada");
	CHECK(r.f.gtc.laser_gap == 0 && r.f.gtc.laser_offset == 0 && r.f.gtc.laser_en_end_ext == 0 &&
	      r.f.gtc.laser_en_start_ext == 0 && r.f.gtc.dlos_enable == 0,
	      "láser/DLOS con los valores de fábrica");
	CHECK_STR(r.f.gpe.gpe_fw, "falcon_gpe_fw.bin");
	CHECK(r.f.gpe.gpe_num_pe == 4 && r.f.gpe.gpe_uni_mask == 0xF, "GPE de fábrica");
	CHECK(r.f.lct_calls == 1 && r.f.lct_uni == 3 && r.f.lct_capture == LCT_CAPTURE_MGMT,
	      "LCT por defecto: UNI 3, captura mgmt");
	CHECK(r.f.gtc.ploam_timeout_1 == 11000 && r.f.gtc.ploam_timeout_2 == 100, "T01/T02");

	/* MIB: ONT-G, ONT2-G, Software image */
	CHECK(attr_eq(&r, 256, 0, 0, "ZZZZ", 4), "ONT-G vendor id");
	CHECK(attr_eq(&r, 256, 0, 1, HW1_NUL, 14), "ONT-G version, pad 0x00");
	CHECK(attr_eq(&r, 256, 0, 2, SER_A, 8), "ONT-G serial (mismos 8 bytes)");
	CHECK(attr_eq(&r, 257, 0, 0, EQ_NUL, 20), "ONT2-G equipment id, pad 0x00");
	CHECK(attr_eq(&r, 257, 0, 1, "\xa0", 1), "ONT2-G OMCC version");
	CHECK(attr_eq(&r, 7, 0, 0, IMG0_NUL, 14), "SW image 0 version, pad 0x00");
	CHECK(attr_eq(&r, 7, 1, 0, IMG1_NUL, 14), "SW image 1 version, pad 0x00");
	CHECK(attr_eq(&r, 7, 0, 1, "\x01", 1), "SW 0 committed=1 (sw_committed=0)");
	CHECK(attr_eq(&r, 7, 1, 1, "\x00", 1), "SW 1 committed=0");
	CHECK(attr_eq(&r, 7, 0, 2, "\x00", 1), "SW 0 active=0 (sw_active=1)");
	CHECK(attr_eq(&r, 7, 1, 2, "\x01", 1), "SW 1 active=1");
	p = attr(&r, 7, 0, 3, &len);
	CHECK(p && len == 1 && p[0] == 0, "sin sw_valid, is_valid queda 0");

	no_secret_leak("log", r.log.all);
	omcid_tick(&r.d, &r.sink);
	CHECK(slurp(r.stp, file, sizeof file) > 0, "estado escrito");
	no_secret_leak("status.json", file);
	CHECK(strstr(file, "\"line_enabled\":false") != NULL, "estado: línea apagada");
	CHECK(strstr(file, "\"lct_capture_state\":\"applied\"") != NULL,
	      "estado: la captura del LCT quedó aplicada");
	rig_close(&r);
	{
		const char *p = strstr(r.f.seq, "line_enable(0)");

		CHECK(p && strstr(p + strlen("line_enable(0)"), "line_enable(0)") == NULL,
		      "line_enable(0) una vez; el stop no lo repite");
		CHECK(strstr(r.f.seq, "line_enable(1)") == NULL, "sin --line-enable no hay enable=1");
	}

	/* sip_server: ME 137 -> ME 157, solo el host (sin puerto); nunca la URL del ACS ni el numero. */
	{
		char err[128], js[512];

		rig_open(&r, 0, ID_A);
		CHECK(omci_mib_parse(r.mib,
				     "157 1 1 \"http://a.example.net/x\\0\\0\\0\"\n"
				     "157 2 1 \"ims.example.net:5060\\0\\0\\0\\0\\0\"\n"
				     "157 3 1 \"+59800000000\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n"
				     "137 32770 0xffff 2\n", err, sizeof err) == 0, "sip_server: MIB de prueba");
		omcid_status_json(&r.d, js, sizeof js);
		CHECK(strstr(js, "\"sip_server\":\"ims.example.net\"") != NULL, "sip_server: host sin puerto");
		CHECK(strstr(js, "+598") == NULL && strstr(js, "a.example") == NULL, "sip_server: nada mas que el host");
		rig_close(&r);
		rig_open(&r, 0, ID_A);
		CHECK(omci_mib_parse(r.mib, "157 1 1 \"http://a.example.net/x\\0\\0\\0\"\n137 32770 0xffff 1\n",
				     err, sizeof err) == 0, "sip_server: MIB con URL");
		omcid_status_json(&r.d, js, sizeof js);
		CHECK(strstr(js, "\"sip_server\":\"\"") != NULL, "sip_server: una URL no es un host");
		rig_close(&r);
		rig_open(&r, 0, ID_A);
		omcid_status_json(&r.d, js, sizeof js);
		CHECK(strstr(js, "\"sip_server\":\"\"") != NULL, "sip_server: vacio sin ME 137");
		rig_close(&r);
	}

	/* sip_auth: ME 148 -> archivo 0600 aparte (usuario = attr 1 + attr 4); nunca en status.json. */
	{
		char err[128], js[512], ap[256], got[256];
		struct stat st;

		rig_open(&r, 0, ID_A);
		path_in(ap, sizeof ap, "sip_auth");
		unlink(ap);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 2 1 \"+59800000000@ims.example.\" \"s3cr3t!pw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 2 2\n", err, sizeof err) == 0, "sip_auth: MIB de prueba");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 &&
		      strcmp(got, "user=+59800000000@ims.example.net\npassword=s3cr3t!pw\n") == 0,
		      "sip_auth: usuario (attr 1+4) y clave");
		CHECK(stat(ap, &st) == 0 && (st.st_mode & 0777) == 0600, "sip_auth: modo 0600");
		slurp(r.stp, js, sizeof js);
		CHECK(strstr(js, "s3cr3t") == NULL && strstr(js, "59800000000") == NULL, "sip_auth: nada en status.json");
		CHECK(strstr(r.log.all, "s3cr3t") == NULL, "sip_auth: nada en el log");
		rig_close(&r);
		/* puntero de seguridad 0xffff (el OLT desvinculo): se encuentra igual la unica ME 148 */
		rig_open(&r, 0, ID_A);
		unlink(ap);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 2 1 \"+59800000000@ims.example.\" \"s3cr3t!pw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 0xffff 2\n", err, sizeof err) == 0, "sip_auth: MIB sin puntero");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 && strstr(got, "password=s3cr3t!pw") != NULL,
		      "sip_auth: respaldo sin puntero de seguridad");
		rig_close(&r);
		/* sin ME 148 no hay archivo */
		rig_open(&r, 0, ID_A);
		unlink(ap);
		r.d.cfg.sip_auth_path = ap;
		omcid_tick(&r.d, &r.sink);
		CHECK(access(ap, F_OK) != 0, "sip_auth: sin ME 148 no hay archivo");
		rig_close(&r);
	}

	/* Hallazgos de la revision de Codex: escritura fallida se reintenta, temporal previo 0644, dos hosts en ME 137. */
	{
		char err[128], js[512], ap[256], dir[128], tmpf[300], got[256];
		struct stat st;
		int fd;

		rig_open(&r, 0, ID_A);
		path_in(dir, sizeof dir, "nodir");
		rmdir(dir);
		snprintf(ap, sizeof ap, "%s/sip_auth", dir);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 2 1 \"+59800000000@ims.example.\" \"s3cr3t!pw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 2 2\n", err, sizeof err) == 0, "retry: MIB de prueba");
		omcid_tick(&r.d, &r.sink);
		CHECK(access(ap, F_OK) != 0, "retry: sin directorio no hay archivo");
		CHECK(mkdir(dir, 0700) == 0, "retry: mkdir");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 && strstr(got, "password=s3cr3t!pw") != NULL,
		      "retry: una escritura fallida se reintenta en el tick siguiente");
		unlink(ap);
		rmdir(dir);
		rig_close(&r);

		rig_open(&r, 0, ID_A);
		path_in(ap, sizeof ap, "sip_auth");
		unlink(ap);
		snprintf(tmpf, sizeof tmpf, "%s.tmp", ap);
		unlink(tmpf);
		fd = open(tmpf, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		CHECK(fd >= 0, "tmp previo: crear");
		if (fd >= 0) {
			fchmod(fd, 0644);
			close(fd);
		}
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 2 1 \"+59800000000@ims.example.\" \"s3cr3t!pw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 2 2\n", err, sizeof err) == 0, "tmp previo: MIB de prueba");
		omcid_tick(&r.d, &r.sink);
		CHECK(stat(ap, &st) == 0 && (st.st_mode & 0777) == 0600, "tmp previo 0644: el archivo final es 0600");
		unlink(ap);
		rig_close(&r);

		rig_open(&r, 0, ID_A);
		CHECK(omci_mib_parse(r.mib,
				     "157 5 1 \"acs.example.net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 1 0xffff 5\n"
				     "157 2 1 \"ims.example.net:5060\\0\\0\\0\\0\\0\"\n148 2 1 \"+59800000000@ims.example.\" \"s3cr3t!pw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 2 2\n", err, sizeof err) == 0, "dos hosts: MIB de prueba");
		omcid_status_json(&r.d, js, sizeof js);
		CHECK(strstr(js, "\"sip_server\":\"ims.example.net\"") != NULL,
		      "dos hosts: gana el 137 con puntero de seguridad real, no el primero");
		rig_close(&r);
	}

	/* Retiro de la ME 148: si el unlink falla, el archivo con la clave vieja se reintenta (Codex ronda 2). */
	if (geteuid() != 0) {
		char ap[256], dir[128];
		FILE *f;

		rig_open(&r, 0, ID_A);
		path_in(dir, sizeof dir, "rodir");
		chmod(dir, 0700);
		unlink(dir);
		CHECK(mkdir(dir, 0700) == 0 || errno == EEXIST, "unlink: mkdir");
		snprintf(ap, sizeof ap, "%s/sip_auth", dir);
		f = fopen(ap, "w");
		CHECK(f != NULL, "unlink: crear el archivo");
		if (f) {
			fputs("user=old\npassword=oldpw\n", f);
			fclose(f);
		}
		r.d.cfg.sip_auth_path = ap;
		snprintf(r.d.last_auth, sizeof r.d.last_auth, "user=old\npassword=oldpw\n");
		chmod(dir, 0500);
		omcid_tick(&r.d, &r.sink);
		CHECK(access(ap, F_OK) == 0, "unlink: con el directorio de solo lectura el archivo sigue");
		chmod(dir, 0700);
		omcid_tick(&r.d, &r.sink);
		CHECK(access(ap, F_OK) != 0, "unlink: el fallo se reintenta en el tick siguiente y borra la clave vieja");
		rmdir(dir);
		rig_close(&r);
	}

	/* Forma real del MIB de Antel: ME 148 inst. 1 = login del ACS, inst. 2 = SIP; el puntero de la ME 137 llega desvinculado (0xffff). */
	{
		char err[128], ap[256], got[256];

		path_in(ap, sizeof ap, "sip_auth");
		/* ACS primero, SIP despues, 137 desvinculada: gana la que tiene forma user@dominio */
		rig_open(&r, 0, ID_A);
		unlink(ap);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 1 3 \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n148 2 3 \"+59800000000@ims.example.\" \"realpw123\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 0xffff 2\n", err, sizeof err) == 0, "148 reales: MIB");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 &&
		      strcmp(got, "user=+59800000000@ims.example.net\npassword=realpw123\n") == 0 && strstr(got, "acsuser") == NULL,
		      "148 reales: con dos ME 148 gana la SIP (user@dominio), no la del ACS");
		unlink(ap);
		rig_close(&r);
		/* dos ME 148 sin forma SIP: ambiguo, no se publica ninguna */
		rig_open(&r, 0, ID_A);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 1 3 \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n148 2 3 \"otheruser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"otherpw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 0xffff 2\n", err, sizeof err) == 0, "ambiguo: MIB");
		omcid_tick(&r.d, &r.sink);
		CHECK(access(ap, F_OK) != 0, "ambiguo: dos ME 148 sin user@dominio no publican ninguna");
		rig_close(&r);
		/* una sola ME 148, usuario sin @: se usa */
		rig_open(&r, 0, ID_A);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "148 2 3 \"otheruser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"otherpw\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32770 0xffff 2\n", err, sizeof err) == 0, "unica: MIB");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 && strstr(got, "user=otheruser\n") != NULL,
		      "unica: una sola ME 148 sin @ se usa");
		unlink(ap);
		rig_close(&r);
	}

	/* Topologia real de Antel: 137/32769 (seguridad 148/1 = ACS, direccion 157/1 = URL) y 137/32770 (seguridad 0xffff, direccion 157/2 = host SIP). */
	{
		char err[128], ap[256], got[256], js[512];

		rig_open(&r, 0, ID_A);
		path_in(ap, sizeof ap, "sip_auth");
		unlink(ap);
		r.d.cfg.sip_auth_path = ap;
		CHECK(omci_mib_parse(r.mib, "157 1 1 \"http://a.example.net/x\\0\\0\\0\"\n157 2 1 \"ims.example.net:5060\\0\\0\\0\\0\\0\"\n148 1 3 \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"acsuser\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n148 2 3 \"+59800000000@ims.example.\" \"realpw123\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\" \"net\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n137 32769 1 1\n137 32770 0xffff 2\n", err, sizeof err) == 0,
		      "topologia real: MIB");
		omcid_tick(&r.d, &r.sink);
		CHECK(slurp(ap, got, sizeof got) > 0 && strcmp(got, "user=+59800000000@ims.example.net\npassword=realpw123\n") == 0 &&
		      strstr(got, "acsuser") == NULL,
		      "topologia real: la ME 137 del ACS (URL) no aporta credenciales; se usa la SIP");
		omcid_status_json(&r.d, js, sizeof js);
		CHECK(strstr(js, "\"sip_server\":\"ims.example.net\"") != NULL, "topologia real: sip_server es el host, no la URL");
		unlink(ap);
		rig_close(&r);
	}

	/* El ioctl falla: se loguea y siguen OMCI y el arranque. line_on queda en 0. */
	rig_open(&r, 0, ID_A);
	r.f.fail = "line_enable(0)";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "fallo de line_enable(0) no aborta");
	CHECK(strstr(r.f.seq, "gpe_init password_set gpe_ll_enable lct_setup line_enable(0) omci_enable") != NULL,
	      "tras el fallo de line_enable(0) sigue omci");
	CHECK(strstr(r.log.all, "init: line_enable(0) failed") != NULL,
	      "el fallo de line_enable(0) queda en el log");
	CHECK(strstr(r.log.all, "init: line NOT enabled") != NULL,
	      "el log de línea apagada sigue aunque el ioctl falle");
	CHECK(!r.d.line_on && r.f.line_on_calls == 0, "el fallo no enciende la línea");
	rig_close(&r);
}

/* sw_valid0/1 son el is_valid de cada software image. No salen de sw_active.
 * La instancia cuya clave falta no se pisa. */
static void test_sw_valid(void)
{
	struct rig r;

	rig_open(&r, 0, "sw_active=0\nsw_valid0=1\n");
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start con sw_valid0");
	CHECK(attr_eq(&r, 7, 0, 2, "\x01", 1), "SW 0 activa");
	CHECK(attr_eq(&r, 7, 0, 3, "\x01", 1), "ME 7/0 is_valid sigue a sw_valid0");
	CHECK(attr_eq(&r, 7, 1, 3, "\x00", 1), "ME 7/1 sin sw_valid1 queda 0");
	rig_close(&r);
}

static void test_start_line(void)
{
	struct rig r;

	rig_open(&r, 1, ID_A);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init serial_set gtc_init cfg_set gpe_init password_set "
			   "gpe_ll_enable lct_setup omci_enable line_enable(1)");
	CHECK(strstr(r.f.seq, "line_enable(0)") == NULL, "con línea pedida no se manda enable=0");
	CHECK(r.d.line_on, "línea habilitada a pedido");
	omcid_stop(&r.d);
	CHECK(r.f.line == 0 && !r.d.line_on, "stop apaga la línea");
	CHECK(strstr(r.f.seq, "line_enable(1) line_enable(0)") != NULL, "stop pide LINE_ENABLE(0)");
	omci_mib_free(r.mib);
}

static void test_start_absent_invalid(void)
{
	struct rig r;
	size_t len;
	const uint8_t *before, *after;
	uint8_t keep[8];

	rig_open(&r, 1, NULL);
	before = attr(&r, 256, 0, 2, &len);
	memcpy(keep, before, 8);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "ausente: start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init gtc_init gpe_init gpe_ll_enable lct_setup "
			   "line_enable(0) omci_enable");
	CHECK(r.f.line_on_calls == 0 && !r.d.line_on,
	      "ausente: enable=0 no enciende la línea (ranging pospuesto)");
	CHECK(r.d.id_state == IDENT_ABSENT && !r.d.pon_programmed, "ausente: estado");
	after = attr(&r, 256, 0, 2, &len);
	CHECK(memcmp(after, keep, 8) == 0, "ausente: el MIB no cambia");
	rig_close(&r);

	rig_open(&r, 1, "serial=ZZZZDEADBEEF\nbasura\n");
	CHECK(omcid_start(&r.d, &r.sink) == 0, "inválida: start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init gtc_init gpe_init gpe_ll_enable lct_setup "
			   "line_enable(0) omci_enable");
	CHECK(r.d.id_state == IDENT_INVALID && r.f.line_on_calls == 0 && !r.d.line_on,
	      "inválida: enable=0, sin línea");
	CHECK(attr_eq(&r, 256, 0, 2, keep, 8), "inválida: MIB intacto");
	rig_close(&r);

	/* serial inválido + password válido: no hay PON completo, no se inventa nada */
	rig_open(&r, 1, "serial=zzzzDEADBEEF\nploam_password=00112233445566778899\n");
	CHECK(omcid_start(&r.d, &r.sink) == 0, "serial inválido: start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init gtc_init gpe_init gpe_ll_enable lct_setup "
			   "line_enable(0) omci_enable");
	CHECK(r.f.line_on_calls == 0 && !r.d.line_on && !r.d.pon_programmed,
	      "serial inválido: enable=0, sin ranging");
	rig_close(&r);

	/* sólo serial: se programa el serial pero no se arranca el ranging */
	rig_open(&r, 1, "serial=ZZZZDEADBEEF\n");
	CHECK(omcid_start(&r.d, &r.sink) == 0, "sólo serial: start ok");
	CHECK_STR(r.f.seq, "ploam_state ploam_init serial_set gtc_init gpe_init gpe_ll_enable "
			   "lct_setup line_enable(0) omci_enable");
	CHECK(r.f.line_on_calls == 0 && !r.d.line_on, "sólo serial: enable=0, sin línea");
	rig_close(&r);
}

static void test_hw_failure(void)
{
	static const char *const ops[] = { "ploam_init", "gtc_init", "gpe_init", "omci_enable" };
	size_t i;

	for (i = 0; i < sizeof ops / sizeof ops[0]; i++) {
		struct rig r;
		char *hit;

		rig_open(&r, 1, ID_A);
		r.f.fail = ops[i];
		CHECK(omcid_start(&r.d, &r.sink) != 0, "una operación falla -> start falla");
		hit = strstr(r.f.seq, ops[i]);
		CHECK(hit && hit[strlen(ops[i])] == '\0', "no sigue después de la que falló");
		CHECK(r.f.line_on_calls == 0, "si falla el init nunca se pide la línea");
		rig_close(&r);
	}
}

/* serial_set, cfg_set y password_set no abortan. La gestión corre y no hay
 * line_enable(1): pon_programmed queda en 0. password_set va después de
 * gpe_init porque el driver lo rechaza antes. */
static void test_identity_failure_continues(void)
{
	static const char *const ops[] = { "serial_set", "cfg_set", "password_set" };
	static const char *const seq =
		"ploam_state ploam_init serial_set gtc_init cfg_set gpe_init password_set "
		"gpe_ll_enable lct_setup line_enable(0) omci_enable";
	size_t i;

	for (i = 0; i < sizeof ops / sizeof ops[0]; i++) {
		struct rig r;
		char expect[80];

		rig_open(&r, 1, ID_A);
		r.f.fail = ops[i];
		CHECK(omcid_start(&r.d, &r.sink) == 0, "un fallo de identidad no aborta");
		CHECK_STR(r.f.seq, seq);
		CHECK(strstr(r.f.seq, "gpe_init") != NULL, "corre gpe_init");
		CHECK(strstr(r.f.seq, "gpe_ll_enable") != NULL, "corre gpe_ll_enable");
		CHECK(strstr(r.f.seq, "lct_setup") != NULL, "corre lct_setup");
		CHECK(strstr(r.f.seq, "line_enable(0)") != NULL, "corre line_enable(0)");
		CHECK(strstr(r.f.seq, "line_enable(1)") == NULL, "sin pon_programmed no hay enable=1");
		CHECK(!r.d.pon_programmed && !r.d.line_on && r.f.line_on_calls == 0,
		      "ranging pospuesto, línea apagada");
		snprintf(expect, sizeof expect, "init: %s failed", ops[i]);
		CHECK(strstr(r.log.all, expect) != NULL, "el fallo de identidad se loguea");
		CHECK(strstr(r.log.all, "init: PON identity not programmed; ranging postponed") != NULL,
		      "se loguea que el ranging queda pospuesto");
		rig_close(&r);
	}
}

static void test_identity_respawn(void)
{
	static const char *const ops[] = { "serial_set", "cfg_set", "password_set" };
	struct rig r;
	size_t i;

	for (i = 0; i < sizeof ops / sizeof ops[0]; i++) {
		rig_open(&r, 1, ID_A);
		r.f.fail = ops[i];
		CHECK(omcid_start(&r.d, &r.sink) == 0, "frío: fallo de identidad no aborta");
		CHECK(r.f.gpe_up && !r.d.pon_programmed && r.f.line_on_calls == 0,
		      "frío: driver arriba, identidad fallida y línea apagada");
		r.f.seq[0] = 0;
		omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
		CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn tras fallo de identidad");
		CHECK(strstr(r.f.seq, "line_enable(1)") == NULL && r.f.line_on_calls == 0,
		      "respawn no habilita línea sin identidad programada");
		CHECK(!r.d.pon_programmed && !r.d.line_on && r.f.line == 0,
		      "respawn conserva línea apagada");
		rig_close(&r);
	}

	/* Un driver que conserva la line on tampoco puede quedar en O5
	 * si la nueva programación de identidad falla. */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.fail = "cfg_set";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn con línea heredada y fallo de identidad");
	CHECK(!r.d.pon_programmed && !r.d.line_on && r.f.line == 0,
	      "fallo de identidad apaga línea heredada");
	CHECK(strstr(r.f.seq, "line_enable(1)") == NULL,
	      "fallo de identidad nunca habilita la línea");
	rig_close(&r);

	/* Si el sondeo falla, la línea puede seguir encendida aunque no se adopte. */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.fail = "line_get";
	r.f.fail2 = "cfg_set";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn con fallos de sondeo e identidad");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(!r.d.pon_programmed && !r.d.line_on && r.f.line == 0,
	      "fallos de sondeo e identidad apagan línea heredada");
	rig_close(&r);

	rig_open(&r, 1, ID_A);
	CHECK(omcid_start(&r.d, &r.sink) == 0 && r.d.pon_programmed,
	      "frío: identidad programada");
	omcid_stop(&r.d);
	r.f.seq[0] = 0;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn tras identidad exitosa");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable line_enable(1)");
	CHECK(r.d.pon_programmed && r.d.line_on && r.f.line == 1,
	      "respawn reprograma identidad y habilita línea");
	rig_close(&r);
}

static void test_marker_and_respawn(void)
{
	struct rig r;

	/* marcador: ploam_init ya hecho en esta vida del driver */
	rig_open(&r, 0, ID_A);
	r.cfg.ploam_marker = r.mkp;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "primer start");
	CHECK(strstr(r.f.seq, "ploam_init") != NULL, "primer start hace ploam_init");
	CHECK(access(r.mkp, F_OK) == 0, "deja el marcador");
	r.f.seq[0] = 0;
	r.f.gpe_up = 0; /* el crash fue antes de gpe_init */
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "segundo start (crash entre ploam_init y gpe_init)");
	CHECK(strstr(r.f.seq, "ploam_init") == NULL, "con marcador no repite ploam_init (segundo worker)");
	CHECK(strstr(r.f.seq, "gpe_init") != NULL, "pero sigue con el resto");
	rig_close(&r);

	/* respawn con el driver ya configurado y la línea arriba */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.state = 5;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn ok");
	/* gpe_init previo no pone onu_is_initialized(); el enable se reenvía. */
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable");
	CHECK(r.d.line_on && r.d.hw_was_up, "adopta la línea existente");
	CHECK(strstr(r.f.seq, "line_enable") == NULL, "respawn con línea arriba no repite line_enable");
	CHECK(attr_eq(&r, 256, 0, 2, SER_A, 8), "el MIB sí se rehace");
	/* cambio de serial con el ranging en marcha */
	r.f.seq[0] = 0;
	put_file("identity", ID_B, 0600);
	CHECK(omcid_reload(&r.d, &r.sink) == 0, "reload tras respawn");
	CHECK_STR(r.f.seq, "line_enable(0) serial_set password_set cfg_set line_enable(1)");
	rig_close(&r);

	/* Respawn con la línea apagada. line_get lee ploam_fsm_enable: enable=0
	 * y "never called" devuelven los dos 0, y la IRQ de la TMU sólo
	 * existe si onu_line_enable_set ya corrió. Un crash entre gpe_init
	 * y ese ioctl deja la cola del LCT sin drenar. Se reenvía enable=0
	 * (no re-pide una IRQ ya instalada) y no es line_on: el stop no
	 * manda otro. */
	rig_open(&r, 0, NULL);
	r.f.gpe_up = 1;
	r.f.line = 0;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn sin línea");
	CHECK_STR(r.f.seq, "line_get gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(!r.d.line_on && r.f.line_on_calls == 0 && r.d.hw_was_up,
	      "respawn no adopta enable=0 como line on");
	rig_close(&r);
	{
		const char *p = strstr(r.f.seq, "line_enable(0)");

		CHECK(p && strstr(p + strlen("line_enable(0)"), "line_enable") == NULL,
		      "stop no repite line_enable: enable=0 no dejó la line on");
	}

	/* want_line + identidad completa + line_get en 0: el stop del proceso
	 * anterior apagó la línea y gpe_init sigue hecho. Hay que enable=1.
	 * enable=0 deja la FSM en O0. Si la línea ya está encendida no se
	 * reenvía (eso está arriba: SIGKILL, line_get adopta). */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 0;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn want_line con línea apagada");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable line_enable(1)");
	CHECK(strstr(r.f.seq, "line_enable(0)") == NULL, "respawn con línea pedida no manda enable=0");
	CHECK(r.d.line_on && r.f.line_on_calls == 1, "want_line reenciende la línea que el stop apagó");
	rig_close(&r);

	/* want_line sin identidad completa: no hay PON, sigue enable=0. */
	rig_open(&r, 1, NULL);
	r.f.gpe_up = 1;
	r.f.line = 0;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn want_line sin identidad");
	CHECK_STR(r.f.seq, "line_get gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(strstr(r.f.seq, "line_enable(1)") == NULL, "sin pon_programmed no hay enable=1");
	CHECK(!r.d.line_on && !r.d.pon_programmed, "sin identidad la línea sigue apagada");
	rig_close(&r);

	/* El get falló: want_line=0 exige apagar aun sin conocer el estado. */
	rig_open(&r, 0, NULL);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.fail = "line_get";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn: fallo de line_get no aborta");
	CHECK_STR(r.f.seq, "line_get gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(r.f.line == 0, "line_get fallido con want_line=0 apaga la línea");
	CHECK(!r.d.line_on, "sin lectura no se adopta la línea");
	rig_close(&r);

	/* Con la línea pedida, el sondeo fallido exige apagarla a ciegas. */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.fail = "line_get";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn want_line: fallo de line_get no aborta");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(r.f.line == 0 && !r.d.line_on, "sin lectura se apaga la línea heredada");
	rig_close(&r);

	/* El reenvío falla: se loguea, sigue OMCI y line_on queda en 0. */
	rig_open(&r, 0, NULL);
	r.f.gpe_up = 1;
	r.f.line = 0;
	r.f.fail = "line_enable(0)";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn: fallo de line_enable(0) no aborta");
	CHECK(strstr(r.f.seq, "line_get gpe_ll_enable lct_setup line_enable(0) omci_enable") != NULL,
	      "tras el fallo de line_enable(0) en respawn sigue omci");
	CHECK(strstr(r.log.all, "init: line_enable(0) failed") != NULL,
	      "el fallo de line_enable(0) en respawn queda en el log");
	CHECK(!r.d.line_on && r.f.line_on_calls == 0, "el fallo en respawn no enciende la línea");
	rig_close(&r);

	/* enable=1 del respawn falla: el arranque no queda en éxito con la línea apagada. */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 0;
	r.f.fail = "line_enable(1)";
	CHECK(omcid_start(&r.d, &r.sink) != 0, "respawn: fallo de line_enable(1) aborta");
	CHECK(strstr(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable line_enable(1)") != NULL,
	      "el fallo de enable=1 es después de omci");
	CHECK(strstr(r.f.seq, "line_enable(0)") == NULL, "el fallo no cae a enable=0");
	CHECK(!r.d.line_on, "enable=1 fallido no deja line_on");
	rig_close(&r);

	/* --force-hw-init ignora el sondeo y corre el frío entero, aunque
	 * el driver ya esté arriba. Un return después de ploam_init no alcanza.
	 * Tras gpe_init señala al init: gpon-lan no puede correr antes. */
	rig_open(&r, 0, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.cfg.force_hw_init = 1;
	{
		char done[256];

		path_in(done, sizeof done, "force-gpe-done");
		unlink(done);
		r.cfg.force_gpe_done = done;
		omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
		CHECK(omcid_start(&r.d, &r.sink) == 0, "force");
		CHECK(access(done, F_OK) == 0, "force señala gpe_init para gpon-lan");
	}
	CHECK_STR(r.f.seq, "ploam_init serial_set gtc_init cfg_set gpe_init password_set "
			   "gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(strstr(r.f.seq, "ploam_state") == NULL, "force no sondea");
	CHECK(strstr(r.f.seq, "line_get") == NULL, "force no adopta la línea del respawn");
	rig_close(&r);

	rig_open(&r, 0, ID_A);
	r.f.gpe_up = 1;
	r.f.fail = "gpe_init";
	r.cfg.force_hw_init = 1;
	{
		char done[256];

		path_in(done, sizeof done, "force-gpe-done");
		unlink(done);
		r.cfg.force_gpe_done = done;
		omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
		CHECK(omcid_start(&r.d, &r.sink) != 0, "force: gpe_init fallido aborta");
		CHECK(access(done, F_OK) != 0, "gpe_init fallido no señala a gpon-lan");
	}
	rig_close(&r);

	{
		char p[256];

		path_in(p, sizeof p, "force-hw-init");
		unlink(p);
		CHECK(omcid_consume_force_stamp(NULL) == 0, "stamp NULL");
		CHECK(omcid_consume_force_stamp(p) == 0, "stamp ausente");
		put_file("force-hw-init", "1\n", 0644);
		CHECK(omcid_consume_force_stamp(p) == 1, "stamp presente");
		CHECK(access(p, F_OK) != 0, "el stamp se consume");
		CHECK(omcid_consume_force_stamp(p) == 0, "el respawn no vuelve a ver el stamp");
	}
}

static void test_want_line_off(void)
{
	struct rig r;

	/* Arranque frío: una línea heredada no debe sobrevivir a want_line=0. */
	rig_open(&r, 0, ID_A);
	r.f.line = 1;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "frío con línea heredada");
	CHECK(strstr(r.f.seq, "line_enable(0)") != NULL && r.f.line == 0 &&
	      r.f.line_on_calls == 0,
	      "frío apaga línea heredada");
	CHECK(strstr(r.log.all, "inherited line") != NULL, "frío registra la línea heredada");
	rig_close(&r);

	/* Respawn: line_get sí detecta la línea que dejó encendida otro proceso. */
	rig_open(&r, 0, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn con línea heredada");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup line_enable(0) omci_enable");
	CHECK(r.f.line == 0 && !r.d.line_on && r.f.line_on_calls == 0,
	      "respawn apaga línea heredada sin habilitarla");
	CHECK(strstr(r.log.all, "inherited line") != NULL, "respawn registra la línea heredada");
	rig_close(&r);

	/* HUP con un estado heredado on tampoco autoriza volver a encender. */
	rig_open(&r, 0, ID_A);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start antes de HUP");
	r.d.line_on = r.f.line = 1;
	r.f.seq[0] = 0;
	put_file("identity", ID_B, 0600);
	CHECK(omcid_reload(&r.d, &r.sink) == 0, "HUP con want_line=0");
	CHECK_STR(r.f.seq, "line_enable(0) serial_set password_set cfg_set");
	CHECK(r.f.line == 0 && !r.d.line_on && r.f.line_on_calls == 0,
	      "HUP no vuelve a encender la línea");
	rig_close(&r);
}

static void test_rerange(void)
{
	struct rig r;
	char before[512];
	const char *const identity_failures[] = { "serial_set", "password_set", "cfg_set" };
	size_t i;

	rig_open(&r, 1, ID_A);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start");
	r.f.seq[0] = 0;

	/* mismo contenido, otra escritura: nada */
	put_file("identity", ID_A, 0600);
	CHECK(omcid_reload(&r.d, &r.sink) == 0, "reload igual");
	CHECK_STR(r.f.seq, "");
	CHECK(r.d.reranges == 0, "sin re-ranging");

	/* cambia serial y password */
	put_file("identity", ID_B, 0600);
	CHECK(omcid_reload(&r.d, &r.sink) == 0, "reload distinto");
	CHECK_STR(r.f.seq, "line_enable(0) serial_set password_set cfg_set line_enable(1)");
	CHECK(memcmp(r.f.serial, SER_B, 8) == 0, "serial nuevo");
	CHECK(r.d.reranges == 1 && r.d.line_on, "contador y línea");
	CHECK(attr_eq(&r, 256, 0, 2, SER_B, 8), "MIB con serial nuevo");
	CHECK(attr_eq(&r, 256, 0, 1, HW2_NUL, 14), "MIB con versión nueva");
	CHECK(attr_eq(&r, 256, 0, 0, "ZZZZ", 4), "claves ausentes no pisan el MIB");
	CHECK(strstr(r.log.all, "re-ranging: serial ploam_password changed") != NULL, "log por nombres");
	no_secret_leak("log", r.log.all);

	/* sólo cambia un atributo que no es del PON */
	r.f.seq[0] = 0;
	put_file("identity", "serial=ZZZZ0BADF00D\nploam_password=ffeeddccbbaa99887766\nhw_version=HW-3\n", 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "");
	CHECK(attr_eq(&r, 256, 0, 1, HW3_NUL, 14), "MIB cambia sin tocar el GTC");

	/* sólo el password */
	put_file("identity", "serial=ZZZZ0BADF00D\nploam_password=00112233445566778899\n", 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "line_enable(0) serial_set password_set cfg_set line_enable(1)");
	CHECK(r.d.reranges == 2, "segundo re-ranging");
	CHECK(strstr(r.log.all, "re-ranging: ploam_password changed") != NULL, "log sólo password");

	/* archivo ausente o inválido: no se pisa nada */
	r.f.seq[0] = 0;
	unlink(r.idp);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "");
	CHECK(r.d.line_on && r.d.id_state == IDENT_ABSENT, "ausente: sigue todo igual");
	put_file("identity", "serial=ZZZZ00000001\nbasura\n", 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "");
	CHECK(r.d.id_state == IDENT_INVALID, "inválido");
	/* clave de serial inválida: no cuenta como cambio */
	put_file("identity", "serial=zzzz00000001\n", 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "");
	snprintf(before, sizeof before, "%.500s", r.log.all);
	no_secret_leak("log", before);

	/* el reload falla a mitad: la línea queda apagada, nunca prendida */
	r.f.fail = "password_set";
	put_file("identity", ID_A, 0600);
	r.f.seq[0] = 0;
	CHECK(omcid_reload(&r.d, &r.sink) != 0, "falla a mitad");
	CHECK(r.f.line == 0 && !r.d.line_on, "falla: línea apagada");
	rig_close(&r);

	for (i = 0; i < sizeof identity_failures / sizeof identity_failures[0]; i++) {
		rig_open(&r, 1, ID_A);
		CHECK(omcid_start(&r.d, &r.sink) == 0 && r.d.pon_programmed && r.d.line_on,
		      "inicio programado antes del fallo de reload");
		r.f.fail = identity_failures[i];
		r.f.seq[0] = 0;
		put_file("identity", ID_B, 0600);
		CHECK(omcid_reload(&r.d, &r.sink) != 0, "reload falla al programar identidad");
		CHECK(!r.d.pon_programmed && !r.d.line_on && r.f.line == 0,
		      "fallo de identidad invalida programación y apaga línea");
		CHECK(strstr(r.f.seq, "line_enable(1)") == NULL,
		      "fallo de identidad no rehabilita línea");
		rig_close(&r);
	}

	/* línea apagada por configuración: re-ranging sin tocar LINE_ENABLE */
	rig_open(&r, 0, ID_A);
	omcid_start(&r.d, &r.sink);
	r.f.seq[0] = 0;
	put_file("identity", ID_B, 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "serial_set password_set cfg_set");
	CHECK(r.f.line_on_calls == 0 && !r.d.line_on, "línea apagada: el re-ranging no la enciende");
	rig_close(&r);

	/* identidad que llega después del arranque */
	rig_open(&r, 1, NULL);
	omcid_start(&r.d, &r.sink);
	r.f.seq[0] = 0;
	put_file("identity", ID_A, 0600);
	omcid_reload(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "serial_set password_set cfg_set line_enable(1)");
	CHECK(r.d.line_on && r.d.reranges == 0, "primer programa enciende y no cuenta como re-ranging");
	rig_close(&r);
}

/* -------------------------------------------------- servicio / SIGHUP / ubus */
static void mk_frame(uint8_t out[OMCI_FRAME_LEN], uint8_t mt, uint16_t cls, uint16_t me,
		     uint16_t mask)
{
	struct omci_frame f;

	memset(&f, 0, sizeof f);
	f.tci = 0x0001;
	f.message_type = mt;
	f.device_id = OMCI_DEVICE_BASELINE;
	f.class_id = cls;
	f.instance = me;
	omci_put_be16(f.contents, mask);
	omci_encode(&f, &omci_passthrough, out);
}

static void test_serve(void)
{
	struct rig r;
	volatile sig_atomic_t hup = 0, term = 0;
	struct omci_transport t;
	uint8_t in[3 * OMCI_FRAME_LEN], outb[8 * OMCI_FRAME_LEN];
	size_t outn = 0;
	char file[512];

	rig_open(&r, 1, ID_A);
	r.d.hup = &hup;
	r.d.term = &term;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start");
	r.f.state = 5;
	r.f.onu = 7;
	r.f.seq[0] = 0;

	/* ME 256 serial y ME 7 vía OMCI: Get, MIB upload, Get */
	mk_frame(in, OMCI_MT_GET | OMCI_AR, 256, 0, omci_mask_bit(2));
	mk_frame(in + OMCI_FRAME_LEN, OMCI_MT_MIB_UPLOAD | OMCI_AR, 2, 0, 0);
	mk_frame(in + 2 * OMCI_FRAME_LEN, OMCI_MT_GET | OMCI_AR, 7, 1, omci_mask_bit(0));
	omci_mem_transport_init(&t, in, sizeof in, outb, sizeof outb, &outn);

	/* SIGHUP pendiente + identidad nueva: se rehace antes de servir */
	put_file("identity", ID_B, 0600);
	hup = 1;
	CHECK(omcid_serve(&r.d, &t, &r.sink, &omci_passthrough) == 0, "serve");
	omci_mem_transport_close(&t);
	CHECK(hup == 0, "SIGHUP consumido");
	CHECK_STR(r.f.seq, "line_enable(0) serial_set password_set cfg_set line_enable(1)");
	CHECK(outn == 3 * OMCI_FRAME_LEN, "tres respuestas");
	CHECK(outb[8] == OMCI_RC_SUCCESS && memcmp(outb + 11, SER_B, 8) == 0,
	      "Get ONT-G serial por OMCI devuelve el serial nuevo");
	CHECK(r.d.upload_done, "MIB upload registrado");
	CHECK(slurp(r.stp, file, sizeof file) > 0, "estado en disco");
	CHECK(strstr(file, "\"ploam\":\"O5\"") && strstr(file, "\"onu_id\":7") &&
	      strstr(file, "\"line_enabled\":true") && strstr(file, "\"upload_done\":true") &&
	      strstr(file, "\"identity\":\"ok\"") && strstr(file, "\"reranges\":1") &&
	      strstr(file, "\"me_count\":"),
	      "estado: ploam, onu_id, línea, upload, identidad, re-ranging, nº ME");
	no_secret_leak("status.json", file);

	/* MIB reset baja upload_done y la identidad sobrevive al reset */
	mk_frame(in, OMCI_MT_MIB_RESET | OMCI_AR, 2, 0, 0);
	omci_mem_transport_init(&t, in, OMCI_FRAME_LEN, outb, sizeof outb, &outn);
	CHECK(omcid_serve(&r.d, &t, &r.sink, &omci_passthrough) == 0, "serve reset");
	omci_mem_transport_close(&t);
	CHECK(!r.d.upload_done, "reset limpia upload_done");
	CHECK(attr_eq(&r, 256, 0, 2, SER_B, 8), "identidad sobrevive al MIB reset");
	CHECK(attr_eq(&r, 7, 1, 0, IMG1_NUL, 14), "SW image sobrevive al MIB reset");

	/* SIGTERM */
	term = 1;
	omci_mem_transport_init(&t, in, OMCI_FRAME_LEN, outb, sizeof outb, &outn);
	CHECK(omcid_serve(&r.d, &t, &r.sink, &omci_passthrough) == 0 && outn == 0, "term corta el bucle");
	omci_mem_transport_close(&t);
	rig_close(&r);

	/* cambio detectado por mtime en el tick (sin SIGHUP) */
	rig_open(&r, 0, ID_A);
	omcid_start(&r.d, &r.sink);
	r.f.seq[0] = 0;
	{
		struct timespec ts[2];
		char p[256];

		put_file("identity", ID_B, 0600);
		path_in(p, sizeof p, "identity");
		ts[0].tv_sec = ts[1].tv_sec = 1000000000;
		ts[0].tv_nsec = ts[1].tv_nsec = 0;
		utimensat(AT_FDCWD, p, ts, 0);
	}
	omcid_tick(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "serial_set password_set cfg_set");
	r.f.seq[0] = 0;
	omcid_tick(&r.d, &r.sink);
	CHECK_STR(r.f.seq, "");
	rig_close(&r);
}

/* gpe_init y después gpe_ll_enable, con la selección de módulos del ioctl. */
static void expect_ll(uint32_t mask, const char *what)
{
	struct init_params p;
	struct gpe_ll_mod_sel got, want;
	unsigned i;

	memset(&p, 0, sizeof p);
	p.gpe_uni_mask = mask;
	memset(&want, 0, sizeof want);
	want.fsqm = 1;
	want.iqm = 1;
	want.tmu = 1;
	for (i = 0; i < 4; i++) {
		want.ictrll[i] = (mask >> i) & 1u;
		want.octrll[i] = (mask >> i) & 1u;
	}
	want.ictrlg = 1;
	want.octrlg = 1;
	omcid_gpe_ll_mod_fill(&got, &p);
	CHECK(memcmp(&got, &want, sizeof got) == 0, what);
}

static void test_gpe_ll_enable(void)
{
	struct rig r;

	rig_open(&r, 1, ID_A);
	r.cfg.params.gpe_uni_mask = 0x5;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start con uni 0x5");
	CHECK(strstr(r.f.seq, "gpe_init password_set gpe_ll_enable lct_setup omci_enable line_enable(1)") != NULL,
	      "orden: gpe_init, password_set, gpe_ll_enable, lct_setup, omci, línea");
	CHECK(r.f.ll.gpe_uni_mask == 0x5, "el enable recibe la máscara UNI");
	CHECK(memcmp(&r.f.ll, &r.cfg.params, sizeof r.f.ll) == 0, "recibe los mismos parámetros");
	expect_ll(0x5, "máscara 0x5: UNI 0 y 2");
	expect_ll(0xF, "fábrica: los cuatro UNI");
	expect_ll(0, "máscara 0: UNI apagados, fsqm/iqm/tmu/ictrlg/octrlg prendidos");
	rig_close(&r);

	/* El ioctl falla: se loguea y el arranque sigue. */
	rig_open(&r, 1, ID_A);
	r.f.fail = "gpe_ll_enable";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "fallo de gpe_ll_enable no aborta");
	CHECK(strstr(r.f.seq, "gpe_init password_set gpe_ll_enable lct_setup omci_enable line_enable(1)") != NULL,
	      "tras el fallo siguen omci y la línea");
	CHECK(strstr(r.log.all, "init: gpe_ll_enable failed") != NULL, "el fallo queda en el log");
	CHECK(r.d.line_on, "la línea se habilita igual");
	rig_close(&r);

	/* gpe_init fallido: no se manda el enable. */
	rig_open(&r, 1, ID_A);
	r.f.fail = "gpe_init";
	CHECK(omcid_start(&r.d, &r.sink) != 0, "gpe_init fallido aborta");
	CHECK(strstr(r.f.seq, "gpe_ll_enable") == NULL, "sin gpe_init no hay enable");
	CHECK(strstr(r.f.seq, "lct_setup") == NULL, "sin gpe_init no hay lct");
	rig_close(&r);

	/* lct_setup falla: se loguea y siguen OMCI y la línea. */
	rig_open(&r, 1, ID_A);
	r.f.fail = "lct_setup";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "fallo de lct_setup no aborta");
	CHECK(strstr(r.f.seq, "gpe_ll_enable lct_setup omci_enable line_enable(1)") != NULL,
	      "tras el fallo de lct siguen omci y la línea");
	CHECK(strstr(r.log.all, "init: lct_setup failed") != NULL, "el fallo de lct queda en el log");
	CHECK(strstr(r.log.all, "máscara en 0") == NULL,
	      "un -1 no afirma que la máscara quedó en 0");
	CHECK(strstr(r.log.all, "captura anterior puede seguir activa") == NULL,
	      "un -1 opaco no afirma que la captura anterior sigue");
	CHECK(strstr(r.log.all, "the requested mask was not written") != NULL,
	      "el fallo dice que no se escribió la máscara pedida");
	{
		char js[512];

		CHECK(omcid_status_json(&r.d, js, sizeof js) > 0, "json tras fallo opaco");
		CHECK(strstr(js, "\"lct_capture_state\":\"unknown\"") != NULL,
		      "estado desconocido si el fallo no es el clear del UNI");
	}
	CHECK(r.d.line_on, "la línea se habilita igual");
	rig_close(&r);

	/* El clear del perfil del propio UNI falló tras el reintento. */
	rig_open(&r, 1, ID_A);
	r.f.lct_rc = LCT_SETUP_PREV_MAY_REMAIN;
	CHECK(omcid_start(&r.d, &r.sink) == 0, "clear del perfil LCT fallido no aborta");
	CHECK(strstr(r.log.all, "init: lct_setup failed") != NULL, "el clear fallido se loguea");
	CHECK(strstr(r.log.all, "captura anterior puede seguir activa") != NULL,
	      "avisa que la captura anterior puede seguir");
	CHECK(strstr(r.log.all, "máscara en 0") == NULL, "no afirma máscara en 0");
	{
		char js[512];

		CHECK(omcid_status_json(&r.d, js, sizeof js) > 0, "json tras clear fallido");
		CHECK(strstr(js, "\"lct_capture_state\":\"previous_may_remain\"") != NULL,
		      "el estado publica que la captura anterior puede seguir");
	}
	CHECK(r.d.line_on, "la línea se habilita igual tras el clear fallido");
	rig_close(&r);

	/* UNI pedido en la config, incluido el 0 (el que comparte el perfil de init). */
	rig_open(&r, 0, ID_A);
	r.cfg.params.lct_uni = 0;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start con lct UNI 0");
	CHECK(r.f.lct_calls == 1 && r.f.lct_uni == 0 && r.f.lct_capture == LCT_CAPTURE_MGMT,
	      "el paso recibe el UNI 0 y la captura mgmt");
	CHECK(strstr(r.log.all, "init: lct UNI 0 capture mgmt: LAN ingress to the CPU, LAN egress") != NULL,
	      "loguea el UNI y la captura");
	rig_close(&r);

	rig_open(&r, 0, ID_A);
	r.cfg.params.lct_capture = LCT_CAPTURE_ALL;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "start con captura all");
	CHECK(r.f.lct_calls == 1 && r.f.lct_capture == LCT_CAPTURE_ALL, "el paso recibe all");
	CHECK(strstr(r.log.all, "init: lct UNI 3 capture all: LAN ingress to the CPU, LAN egress") != NULL,
	      "loguea all");
	rig_close(&r);

	/* Respawn: la sonda ve gpe_init hecho y tiene que reenviar el enable. */
	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.cfg.params.gpe_uni_mask = 0x5;
	omcid_init(&r.d, &r.cfg, &r.hw, r.mib);
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn con gpe ya arriba");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable");
	CHECK(strstr(r.f.seq, "gpe_init") == NULL, "respawn no repite gpe_init");
	CHECK(r.f.ll.gpe_uni_mask == 0x5, "respawn reenvía la máscara UNI");
	CHECK(strstr(r.log.all, "init: gpe_ll_enable failed") == NULL,
	      "un enable exitoso no se loguea como fallo");
	rig_close(&r);

	rig_open(&r, 1, ID_A);
	r.f.gpe_up = 1;
	r.f.line = 1;
	r.f.fail = "gpe_ll_enable";
	CHECK(omcid_start(&r.d, &r.sink) == 0, "respawn: fallo de enable no aborta");
	CHECK_STR(r.f.seq, "line_get serial_set password_set cfg_set gpe_ll_enable lct_setup omci_enable");
	CHECK(strstr(r.log.all, "init: gpe_ll_enable failed") != NULL, "respawn loguea el fallo");
	CHECK(r.d.line_on, "respawn conserva la línea que ya estaba");
	rig_close(&r);
}

/* Lo que hw_gpe_ll_enable mete en el fio_exchange. El fake de onu_hw sólo ve
 * init_params; este camino corre el ioctl real contra un archivo. */
enum { IOC_KEEP = 64 };

struct ioc_item {
	unsigned long cmd;
	uint32_t len;
	uint8_t raw[128];
};

struct ioc_cap {
	int arm;
	int calls;
	int error;
	int rc;
	unsigned long cmd;
	unsigned long fail_cmd; /* si coincide, ese ioctl vuelve con ONU_STATUS_ERR */
	int fail_first;         /* los primeros N ioctl vuelven con ONU_STATUS_ERR */
	int answer_lan;         /* el GET de LAN port devuelve lan_seed (valid=0) */
	int fail_nonzero_profile; /* el primer perfil con máscara de ingreso ≠ 0 falla */
	struct gpe_lan_port_table lan_seed;
	size_t len;
	uint8_t raw[256];
	struct ioc_item item[IOC_KEEP];
	int nitem;
};

static struct ioc_cap g_cap;

int __real_ioctl(int fd, unsigned long request, ...);

int __wrap_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	void *arg;
	struct fio_exchange *ex;

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (!g_cap.arm)
		return __real_ioctl(fd, request, arg);
	g_cap.calls++;
	g_cap.cmd = request;
	g_cap.len = 0;
	ex = arg;
	if (ex && ex->p_data && ex->length <= sizeof g_cap.raw) {
		memcpy(g_cap.raw, ex->p_data, ex->length);
		g_cap.len = ex->length;
	}
	if (g_cap.nitem < IOC_KEEP && ex && ex->p_data &&
	    ex->length <= sizeof g_cap.item[0].raw) {
		struct ioc_item *it = &g_cap.item[g_cap.nitem++];

		it->cmd = request;
		it->len = (uint32_t)ex->length;
		memcpy(it->raw, ex->p_data, ex->length);
	}
	if (ex) {
		int boom = 0;

		if (g_cap.fail_first > 0) {
			g_cap.fail_first--;
			boom = 1;
		}
		if (g_cap.fail_cmd && request == g_cap.fail_cmd)
			boom = 1;
		if (g_cap.fail_nonzero_profile && request == FIO_GPE_EXCEPTION_PROFILE_CFG_SET &&
		    ex->p_data && ex->length >= sizeof(struct gpe_exception_profile_cfg)) {
			const struct gpe_exception_profile_cfg *p = ex->p_data;

			if (p->ingress_exception_mask != 0)
				boom = 1;
		}
		ex->error = boom ? ONU_STATUS_ERR : g_cap.error;
	}
	/* Después de copiar el pedido: la respuesta does not fit en el log. */
	if (g_cap.answer_lan && request == FIO_GPE_TABLE_ENTRY_GET && ex && ex->p_data &&
	    ex->length >= sizeof(union gpe_table_entry_u)) {
		union gpe_table_entry_u *u = ex->p_data;

		if (u->in.id == ONU_GPE_LAN_PORT_TABLE_ID && u->in.index < ONU_GPE_LAN_PORT_TABLE_SIZE) {
			struct gpe_table_entry out;

			memset(&out, 0, sizeof out);
			out.id = u->in.id;
			out.index = u->in.index;
			out.instance = u->in.instance;
			out.data.lan_port = g_cap.lan_seed;
			u->out = out;
		}
	}
	return g_cap.rc;
}

/* Lo que gpe_init deja en la entrada, más un campo que el init no toca.
 * El SET tiene que conservar todo salvo valid. */
static void arm_lct_cap(void)
{
	memset(&g_cap, 0, sizeof g_cap);
	g_cap.arm = 1;
	g_cap.answer_lan = 1;
	g_cap.lan_seed.default_bit30 = 1;
	g_cap.lan_seed.dot1_xstate = 1;
	g_cap.lan_seed.uni_mc_meter_id = 0x123;
	g_cap.lan_seed.uni_bc_meter_id = 0x45;
	g_cap.lan_seed.base_queue_index = 0x2a;
	g_cap.lan_seed.valid = 0;
}

static void fill_want_ll(struct gpe_ll_mod_sel *want, uint32_t mask)
{
	unsigned i;

	memset(want, 0, sizeof *want);
	want->fsqm = 1;
	want->iqm = 1;
	want->tmu = 1;
	for (i = 0; i < 4; i++) {
		want->ictrll[i] = (mask >> i) & 1u;
		want->octrll[i] = (mask >> i) & 1u;
	}
	want->ictrlg = 1;
	want->octrlg = 1;
}

static void test_ll_ioctl_payload(void)
{
	struct onu_hw hw;
	struct init_params p;
	struct gpe_ll_mod_sel want;
	struct gpe_init_data gi;
	char err[80];
	char path[256];

	_Static_assert(sizeof g_cap.raw >= sizeof(struct gpe_init_data), "cap chica");
	_Static_assert(sizeof(struct gpe_ll_mod_sel) == 13 * sizeof(uint32_t), "sel");
	path_in(path, sizeof path, "onu-fake");
	{
		int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);

		CHECK(fd >= 0, "archivo para el fd del hw");
		if (fd >= 0)
			close(fd);
	}
	init_params_default(&p);
	p.gpe_uni_mask = 0x5;
	fill_want_ll(&want, 0x5);
	memset(&g_cap, 0, sizeof g_cap);
	g_cap.arm = 1;
	memset(&hw, 0, sizeof hw);
	if (onu_hw_ioctl_open(&hw, path, err, sizeof err) != 0) {
		CHECK(0, "open del hw sobre el archivo");
		g_cap.arm = 0;
		unlink(path);
		return;
	}

	CHECK(hw.gpe_ll_enable && hw.gpe_ll_enable(hw.ctx, &p) == 0, "enable ok");
	CHECK(g_cap.calls == 1, "un ioctl de enable");
	CHECK(g_cap.cmd == FIO_GPE_LOW_LEVEL_MODULES_ENABLE, "cmd LOW_LEVEL_MODULES_ENABLE");
	CHECK(g_cap.len == sizeof want, "largo de gpe_ll_mod_sel");
	CHECK(memcmp(g_cap.raw, &want, sizeof want) == 0, "payload: fsqm/iqm/tmu/ictrlg/octrlg y UNI 0x5");

	memset(&g_cap, 0, sizeof g_cap);
	g_cap.arm = 1;
	CHECK(hw.gpe_init && hw.gpe_init(hw.ctx, &p) == 0, "gpe_init ok");
	CHECK(g_cap.cmd == FIO_GPE_INIT, "cmd GPE_INIT");
	CHECK(g_cap.len == sizeof gi, "largo de gpe_init_data");
	memcpy(&gi, g_cap.raw, sizeof gi);
	CHECK(memcmp(&gi.ll_mod_sel, &want, sizeof want) == 0, "gpe_init lleva la misma selección");

	/* El driver devuelve -3009 si algún módulo ya estaba prendido y aun así
	 * deja onu_control.init. En respawn es lo esperado. */
	memset(&g_cap, 0, sizeof g_cap);
	g_cap.arm = 1;
	g_cap.error = GPE_STATUS_VALUE_LL_MODULE_ENABLE_ERR;
	CHECK(hw.gpe_ll_enable(hw.ctx, &p) == 0, "LL_MODULE_ENABLE_ERR cuenta como éxito");
	CHECK(g_cap.calls == 1 && g_cap.cmd == FIO_GPE_LOW_LEVEL_MODULES_ENABLE,
	      "el reenvío sí hace el ioctl");
	CHECK(memcmp(g_cap.raw, &want, sizeof want) == 0, "el reenvío lleva la misma selección");

	g_cap.calls = 0;
	g_cap.error = ONU_STATUS_ERR;
	CHECK(hw.gpe_ll_enable(hw.ctx, &p) != 0, "ONU_STATUS_ERR no se ignora");

	g_cap.calls = 0;
	g_cap.error = ONU_STATUS_GPE_NOT_INITIALIZED;
	CHECK(hw.gpe_ll_enable(hw.ctx, &p) != 0, "GPE_NOT_INITIALIZED no se ignora");

	g_cap.calls = 0;
	g_cap.rc = -1;
	g_cap.error = ONU_STATUS_OK;
	CHECK(hw.gpe_ll_enable(hw.ctx, &p) != 0, "ioctl -1 no se ignora");

	g_cap.arm = 0;
	onu_hw_ioctl_close(&hw);
	unlink(path);
}

/* Orden y campos de lct_setup. Lo primero son los perfiles en máscara 0
 * (el del UNI, con un reintento si ese ioctl falla, y después los otros).
 * Si el clear del propio UNI does not fit ni al reintento, no se escribe la
 * máscara pedida y ese perfil puede seguir con 0xffffffff. Si ese clear
 * llegó y un ioctl posterior falla, ese perfil queda en 0. El último
 * ioctl es la máscara pedida y sólo se escribe si todo lo anterior salió
 * bien. Hasta ahí el UNI no redirige. El UNI LCT queda valid=1 sin pisar
 * el resto de la entrada (gpe_lan_exception_cfg_set la relee después).
 * Los tres egress van antes de las excepciones, el mismo ioctl y el mismo
 * struct. Primero el LAN que escribe la netdev (EPN 64+uni, scheduler = EPN,
 * cola (epn-0x40+0x10)*8 = 0x80+uni*8). Después el de CPU que lee lct*
 * (EPN 69, cola 0xa8). Host usa EPN 68, colas 0xa0..0xa7.
 * mgmt: máscara ARP|LOCAL_MAC y snooping sólo en el índice ARP.
 * all: máscara 0xffffffff y snooping 0 en las 32. */
static void expect_lct(uint32_t uni, uint32_t capture)
{
	struct gpe_flat_egress_path path;
	struct gpe_exception_queue_cfg q;
	struct gpe_lan_exception_cfg lan;
	struct gpe_exception_profile_cfg prof;
	union gpe_table_entry_u got_u;
	struct gpe_table_entry set;
	struct gpe_lan_port_table want_lan;
	const uint32_t lan_epn = ONU_GPE_UNI0_EGRESS_PORT_NUMBER + uni;
	const uint32_t lan_qid = (lan_epn - 0x40u + 0x10u) * 8u;
	const uint32_t sbid = ONU_GPE_EPN_VUNI1;
	const uint32_t qid = (ONU_GPE_EPN_VUNI1 - 0x40u + 0x10u) * 8u;
	/* 4 perfiles en 0 + tres caminos + 32 colas + get + set + 4*(get+set+lan) + captura */
	enum { WANT_N = 4 + 3 + 32 + 2 + 4 * 3 + 1 };
	unsigned n = 0;
	uint32_t i;

	_Static_assert(ONU_GPE_UNI0_EGRESS_PORT_NUMBER == 64, "EPN LAN0");
	_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER == 67, "EPN LAN3");
	_Static_assert((64 + 3 - 0x40 + 0x10) * 8 == 0x98, "cola del UNI 3");
	_Static_assert(ONU_GPE_UNI3_EGRESS_PORT_NUMBER < ONU_GPE_SCHEDULER_INDEX_TCONT,
		       "sbid LAN bajo los T-CONT");
	_Static_assert(0x9f < 0xa8, "LAN block below the CPU queue");
	_Static_assert(0x9f < ONU_GPE_DEFAULT_EXCEPTION_QUEUE, "bloque LAN bajo 251");
	_Static_assert(ONU_GPE_EPN_VUNI1 == 69, "EPN de lct");
	_Static_assert((ONU_GPE_EPN_VUNI1 - 0x40 + 0x10) * 8 == 0xa8, "primer qid del EPN 69");
	_Static_assert(ONU_GPE_EPN_VUNI1 != ONU_GPE_SCHEDULER_INDEX_EXCEPTION, "no es el sbid 125");
	_Static_assert(0xa8 != ONU_GPE_DEFAULT_EXCEPTION_QUEUE, "no es la cola 251");
	_Static_assert(ONU_GPE_EPN_VUNI1 < ONU_GPE_SCHEDULER_INDEX_TCONT, "sbid bajo los T-CONT");
	_Static_assert(0xa8 < ONU_GPE_DEFAULT_EXCEPTION_QUEUE, "qid bajo las colas reservadas");
	_Static_assert(ONU_GPE_SCHEDULER_INDEX_OMCI_US == 126, "gpe_init usa el 126");
	_Static_assert(ONU_GPE_QUEUE_INDEX_OMCI_HI_US == 254, "gpe_init usa la 254");
	_Static_assert(ONU_GPE_ALL_PE_MASK == 0x3Fu, "escritura a los seis PE");
	_Static_assert(sizeof g_cap.item[0].raw >= sizeof(struct gpe_table_entry), "item chico para la entrada");
	_Static_assert(sizeof g_cap.item[0].raw >= sizeof(union gpe_table_entry_u), "item chico para el get");
	_Static_assert((int)WANT_N <= (int)IOC_KEEP, "IOC_KEEP no alcanza");
	_Static_assert(WANT_N == 54, "el comentario del conteo");
	_Static_assert(((1u << 15) | (1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
			(1u << ONU_GPE_EXCEPTION_OFFSET_IGMP_MLD) |
			(1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC)) == 0x10818000u,
		       "mascara mgmt");
	_Static_assert((((1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
			 (1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC)) &
			(1u << ONU_GPE_EXCEPTION_OFFSET_ETH)) == 0,
		       "mgmt sin el bit ETH");

	CHECK(g_cap.calls == WANT_N && g_cap.nitem == WANT_N,
	      "54 ioctl: perfiles en 0, tres caminos, 32 colas, valid, 4 puertos, mascara");
	{
		uint32_t order[ONU_GPE_MAX_UNI];
		unsigned k = 0;

		order[k++] = uni;
		for (i = 0; i < ONU_GPE_MAX_UNI; i++) {
			if (i != uni)
				order[k++] = i;
		}
		for (k = 0; k < ONU_GPE_MAX_UNI; k++, n++) {
			memset(&prof, 0, sizeof prof);
			prof.exception_profile = order[k];
			CHECK(g_cap.item[n].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET,
			      "primero se apaga el perfil");
			CHECK(g_cap.item[n].len == sizeof prof &&
				      memcmp(g_cap.item[n].raw, &prof, sizeof prof) == 0,
			      "mascara 0 antes de reconfigurar");
		}
	}
	memset(&path, 0, sizeof path);
	path.num_ports = 1;
	path.base_epn = lan_epn;
	path.base_sbid = lan_epn;
	path.base_qid = lan_qid;
	path.qid_per_sb = 8;
	CHECK(g_cap.item[n].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE, "primero el camino del LAN");
	CHECK(g_cap.item[n].len == sizeof path && memcmp(g_cap.item[n].raw, &path, sizeof path) == 0,
	      "epn 64+uni, sbid = epn, cola 0x80+uni*8, un puerto");
	n++;
	memset(&path, 0, sizeof path);
	path.num_ports = 1;
	path.base_epn = ONU_GPE_EPN_VUNI1;
	path.base_sbid = sbid;
	path.base_qid = qid;
	path.qid_per_sb = 8;
	CHECK(g_cap.item[n].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE, "despues el camino de la CPU");
	CHECK(g_cap.item[n].len == sizeof path && memcmp(g_cap.item[n].raw, &path, sizeof path) == 0,
	      "epn 69, sbid 69, cola 168, un puerto");
	n++;
	memset(&path, 0, sizeof path);
	path.num_ports = 1;
	path.base_epn = ONU_GPE_EPN_VUNI0;
	path.base_sbid = ONU_GPE_EPN_VUNI0;
	path.base_qid = 0xa0;
	path.qid_per_sb = 8;
	CHECK(g_cap.item[n].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE, "camino del host");
	CHECK(g_cap.item[n].len == sizeof path && memcmp(g_cap.item[n].raw, &path, sizeof path) == 0,
	      "EPN 68, colas 160..167");
	n++;
	for (i = 0; i < ONU_GPE_REDIRECTION_TABLE_SIZE; i++, n++) {
		memset(&q, 0, sizeof q);
		q.exception_index = i;
		q.exception_queue = qid;
		q.snooping_enable = (capture == LCT_CAPTURE_MGMT &&
				     (i == 15 || i == ONU_GPE_EXCEPTION_OFFSET_ARP ||
				      i == ONU_GPE_EXCEPTION_OFFSET_IGMP_MLD)) ? 1u : 0u;
		CHECK(g_cap.item[n].cmd == FIO_GPE_EXCEPTION_QUEUE_CFG_SET, "cola de excepcion");
		CHECK(g_cap.item[n].len == sizeof q && memcmp(g_cap.item[n].raw, &q, sizeof q) == 0,
		      q.snooping_enable ? "indice ARP, cola 168, snooping" :
					  "indice i, cola 168, sin snooping");
	}

	memset(&got_u, 0, sizeof got_u);
	got_u.in.id = ONU_GPE_LAN_PORT_TABLE_ID;
	got_u.in.instance = 1;
	got_u.in.index = uni;
	CHECK(n < (unsigned)g_cap.nitem && g_cap.item[n].cmd == FIO_GPE_TABLE_ENTRY_GET,
	      "antes del exception cfg se lee la entrada LAN");
	CHECK(g_cap.item[n].len == sizeof got_u && memcmp(g_cap.item[n].raw, &got_u, sizeof got_u) == 0,
	      "GET: id LAN, instancia 1, indice del UNI");
	n++;

	memset(&set, 0, sizeof set);
	set.id = ONU_GPE_LAN_PORT_TABLE_ID;
	set.instance = ONU_GPE_ALL_PE_MASK;
	set.index = uni;
	want_lan = g_cap.lan_seed;
	want_lan.valid = 1;
	want_lan.queue_marking_mode = 3;
	set.data.lan_port = want_lan;
	CHECK(n < (unsigned)g_cap.nitem && g_cap.item[n].cmd == FIO_GPE_TABLE_ENTRY_SET,
	      "el valid se escribe antes del exception cfg");
	CHECK(g_cap.item[n].len == sizeof set && memcmp(g_cap.item[n].raw, &set, sizeof set) == 0,
	      "valid=1 y el resto de la entrada igual (fid y el centinela)");
	CHECK(((struct gpe_table_entry *)g_cap.item[n].raw)->data.lan_port.valid == 1, "valid queda en 1");
	n++;

	for (i = 0; i < ONU_GPE_MAX_UNI; i++) {
		memset(&got_u, 0, sizeof got_u);
		got_u.in.id = ONU_GPE_LAN_PORT_TABLE_ID;
		got_u.in.instance = 1;
		got_u.in.index = i;
		CHECK(n < (unsigned)g_cap.nitem && g_cap.item[n].cmd == FIO_GPE_TABLE_ENTRY_GET,
		      "lct_lan_valid GET en bucle UNI");
		CHECK(g_cap.item[n].len == sizeof got_u && memcmp(g_cap.item[n].raw, &got_u, sizeof got_u) == 0,
		      "GET UNI i");
		n++;
		memset(&set, 0, sizeof set);
		set.id = ONU_GPE_LAN_PORT_TABLE_ID;
		set.instance = ONU_GPE_ALL_PE_MASK;
		set.index = i;
		set.data.lan_port = want_lan;
		CHECK(n < (unsigned)g_cap.nitem && g_cap.item[n].cmd == FIO_GPE_TABLE_ENTRY_SET,
		      "lct_lan_valid SET en bucle UNI");
		CHECK(g_cap.item[n].len == sizeof set && memcmp(g_cap.item[n].raw, &set, sizeof set) == 0,
		      "SET UNI i");
		n++;
		memset(&lan, 0, sizeof lan);
		lan.lan_port_index = i;
		lan.exception_profile = uni;
		CHECK(n < (unsigned)g_cap.nitem && g_cap.item[n].cmd == FIO_GPE_LAN_EXCEPTION_CFG_SET,
		      "LAN exception cfg en bucle UNI");
		CHECK(g_cap.item[n].len == sizeof lan && memcmp(g_cap.item[n].raw, &lan, sizeof lan) == 0,
		      "perfil = uni, meters en 0");
		n++;
	}
	memset(&prof, 0, sizeof prof);
	prof.exception_profile = uni;
	prof.ingress_exception_mask = capture == LCT_CAPTURE_ALL ? 0xffffffffu :
		((1u << 15) | (1u << ONU_GPE_EXCEPTION_OFFSET_ARP) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_IGMP_MLD) |
		 (1u << ONU_GPE_EXCEPTION_OFFSET_LOCAL_MAC));
	prof.egress_exception_mask = 0;
	CHECK(g_cap.item[n].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET, "la mascara de captura es el ultimo ioctl");
	CHECK(g_cap.item[n].len == sizeof prof && memcmp(g_cap.item[n].raw, &prof, sizeof prof) == 0,
	      capture == LCT_CAPTURE_ALL ? "all: ingreso todo, egreso nada" :
					   "mgmt: ARP y LOCAL_MAC, egreso nada");
	CHECK(n == (unsigned)WANT_N - 1, "el perfil de captura es el ultimo ioctl");
}

static void test_lct_ioctl_payload(void)
{
	struct onu_hw hw;
	char err[80];
	char path[256];

	_Static_assert(sizeof g_cap.item[0].raw >= sizeof(struct gpe_lan_exception_cfg), "item chico");
	path_in(path, sizeof path, "onu-lct");
	{
		int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);

		CHECK(fd >= 0, "archivo para el fd del lct");
		if (fd >= 0)
			close(fd);
	}
	arm_lct_cap();
	memset(&hw, 0, sizeof hw);
	if (onu_hw_ioctl_open(&hw, path, err, sizeof err) != 0) {
		CHECK(0, "open del hw para lct");
		g_cap.arm = 0;
		unlink(path);
		return;
	}
	CHECK(hw.lct_setup && hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) == 0, "lct UNI 3 mgmt ok");
	expect_lct(3, LCT_CAPTURE_MGMT);

	/* Respawn con otro UNI: el perfil 3, que acaba de capturar, queda en 0. */
	arm_lct_cap();
	CHECK(hw.lct_setup(hw.ctx, 0, LCT_CAPTURE_MGMT) == 0, "lct UNI 0 mgmt ok");
	expect_lct(0, LCT_CAPTURE_MGMT);

	arm_lct_cap();
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_ALL) == 0, "lct UNI 3 all ok");
	expect_lct(3, LCT_CAPTURE_ALL);

	arm_lct_cap();
	CHECK(hw.lct_setup(hw.ctx, 3, 2) != 0, "captura desconocida");
	CHECK(g_cap.calls == 0, "captura desconocida no hace ioctl");

	arm_lct_cap();
	g_cap.error = ONU_STATUS_ERR;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) == LCT_SETUP_PREV_MAY_REMAIN,
	      "si el clear del propio UNI falla, la captura anterior puede seguir");
	CHECK(g_cap.calls == 5 && g_cap.nitem == 5,
	      "reintenta el UNI, intenta los otros tres y no sigue");
	{
		static const uint32_t order[] = { 3, 3, 0, 1, 2 };
		struct gpe_exception_profile_cfg prof;
		unsigned i;

		for (i = 0; i < 5; i++) {
			memset(&prof, 0, sizeof prof);
			prof.exception_profile = order[i];
			CHECK(g_cap.item[i].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET,
			      "aunque un apagado falle se reintenta el UNI y se intentan los otros");
			CHECK(g_cap.item[i].len == sizeof prof &&
				      memcmp(g_cap.item[i].raw, &prof, sizeof prof) == 0,
			      "el intento es máscara 0, no la de captura");
		}
	}

	/* El primer ioctl falla y el reintento entra. La máscara pedida
	 * sigue siendo el último de la secuencia. */
	arm_lct_cap();
	g_cap.fail_first = 1;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) == 0, "el reintento del clear alcanza");
	CHECK(g_cap.calls == 55 && g_cap.nitem == 55, "54 de la secuencia más el reintento");
	{
		struct gpe_exception_profile_cfg prof;
		int nonzero = 0;
		int k;

		CHECK(g_cap.item[0].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET, "primer ioctl: clear");
		memcpy(&prof, g_cap.item[0].raw, sizeof prof);
		CHECK(prof.exception_profile == 3 && prof.ingress_exception_mask == 0,
		      "el primer fallo es el clear del UNI 3");
		CHECK(g_cap.item[1].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET, "reintento");
		memcpy(&prof, g_cap.item[1].raw, sizeof prof);
		CHECK(prof.exception_profile == 3 && prof.ingress_exception_mask == 0,
		      "un reintento, misma máscara 0");
		for (k = 0; k < g_cap.nitem; k++) {
			if (g_cap.item[k].cmd != FIO_GPE_EXCEPTION_PROFILE_CFG_SET)
				continue;
			memcpy(&prof, g_cap.item[k].raw, sizeof prof);
			if (prof.ingress_exception_mask == 0)
				continue;
			nonzero++;
			CHECK(k == g_cap.nitem - 1, "la máscara pedida sigue siendo el último ioctl");
			CHECK(prof.exception_profile == 3 && prof.ingress_exception_mask == 0x10818000u,
			      "mgmt después del reintento");
		}
		CHECK(nonzero == 1, "una sola máscara de captura");
	}

	/* Los dos intentos del propio UNI fallan. No se pide mgmt. */
	arm_lct_cap();
	g_cap.fail_first = 2;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) == LCT_SETUP_PREV_MAY_REMAIN,
	      "dos fallos del clear del UNI no escriben mgmt");
	CHECK(g_cap.calls == 5 && g_cap.nitem == 5, "dos del UNI y uno por cada otro");
	{
		static const uint32_t order[] = { 3, 3, 0, 1, 2 };
		struct gpe_exception_profile_cfg prof;
		unsigned i;
		int egress = 0;

		for (i = 0; i < 5; i++) {
			memset(&prof, 0, sizeof prof);
			prof.exception_profile = order[i];
			CHECK(g_cap.item[i].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET, "solo apagados");
			CHECK(g_cap.item[i].len == sizeof prof &&
				      memcmp(g_cap.item[i].raw, &prof, sizeof prof) == 0,
			      "máscara 0 en el clear que falla");
		}
		for (i = 0; i < (unsigned)g_cap.nitem; i++) {
			if (g_cap.item[i].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE)
				egress = 1;
		}
		CHECK(!egress, "no hay camino si el clear del UNI no entró");
	}

	arm_lct_cap();
	g_cap.fail_cmd = FIO_GPE_TABLE_ENTRY_GET;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) != 0, "GET fallido no sigue");
	CHECK(g_cap.calls == 4 + 3 + 32 + 1, "perfiles en 0, tres caminos, colas, y corta en el GET");
	CHECK(g_cap.item[4].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE &&
		      g_cap.item[5].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE,
	      "los dos caminos van despues de apagar y antes de las colas");
	CHECK(g_cap.nitem == g_cap.calls && g_cap.item[g_cap.nitem - 1].cmd == FIO_GPE_TABLE_ENTRY_GET,
	      "el ultimo ioctl es el GET");
	{
		int k;
		int profiles = 0;

		for (k = 0; k < g_cap.nitem; k++) {
			struct gpe_exception_profile_cfg prof;

			if (g_cap.item[k].cmd == FIO_GPE_LAN_EXCEPTION_CFG_SET)
				CHECK(0, "sin exception cfg si la entrada no quedo valida");
			if (g_cap.item[k].cmd != FIO_GPE_EXCEPTION_PROFILE_CFG_SET)
				continue;
			profiles++;
			memcpy(&prof, g_cap.item[k].raw, sizeof prof);
			CHECK(prof.ingress_exception_mask == 0 && prof.egress_exception_mask == 0,
			      "el GET fallido no escribe la mascara de captura");
		}
		CHECK(profiles == 4, "solo los cuatro apagados");
	}

	arm_lct_cap();
	CHECK(hw.lct_setup(hw.ctx, 4, LCT_CAPTURE_MGMT) != 0, "UNI 4 rechazado");
	CHECK(g_cap.calls == 0, "UNI fuera de rango no hace ioctl");

	/* all → mgmt, y falla el primer camino: la máscara 0xffffffff no puede
	 * seguir. Antes de ese ioctl se apagan los cuatro perfiles (el del UNI
	 * primero) y no se llega a escribir la máscara de captura. */
	arm_lct_cap();
	g_cap.fail_cmd = FIO_GPE_FLAT_EGRESS_PATH_CREATE;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) != 0,
	      "un fallo del camino no deja la captura anterior");
	{
		static const uint32_t order[] = { 3, 0, 1, 2 };
		struct gpe_exception_profile_cfg prof;
		unsigned i;

		CHECK(g_cap.nitem == 5, "cuatro perfiles en 0 y corta en el camino");
		for (i = 0; i < 4; i++) {
			memset(&prof, 0, sizeof prof);
			prof.exception_profile = order[i];
			CHECK(g_cap.item[i].cmd == FIO_GPE_EXCEPTION_PROFILE_CFG_SET,
			      "primero se apaga el perfil");
			CHECK(g_cap.item[i].len == sizeof prof &&
				      memcmp(g_cap.item[i].raw, &prof, sizeof prof) == 0,
			      "ingreso 0 y egreso 0");
		}
		CHECK(g_cap.item[4].cmd == FIO_GPE_FLAT_EGRESS_PATH_CREATE,
		      "el fallo es el camino, sin máscara de captura");
	}

	/* Si la escritura de la máscara pedida falla, el perfil del UNI ya
	 * quedó en 0 y no hay ioctl después. */
	arm_lct_cap();
	g_cap.fail_nonzero_profile = 1;
	CHECK(hw.lct_setup(hw.ctx, 3, LCT_CAPTURE_MGMT) != 0,
	      "fallo al escribir la máscara mgmt");
	{
		struct gpe_exception_profile_cfg prof;
		int k, saw_clear = 0, saw_capture = 0, after = 0;

		for (k = 0; k < g_cap.nitem; k++) {
			if (g_cap.item[k].cmd != FIO_GPE_EXCEPTION_PROFILE_CFG_SET)
				continue;
			memcpy(&prof, g_cap.item[k].raw, sizeof prof);
			if (prof.exception_profile == 3 && prof.ingress_exception_mask == 0 &&
			    prof.egress_exception_mask == 0)
				saw_clear = 1;
			if (prof.ingress_exception_mask != 0) {
				saw_capture = 1;
				CHECK(prof.exception_profile == 3, "la máscara pedida es del UNI 3");
				CHECK(k == g_cap.nitem - 1, "no hay ioctl después de la máscara fallida");
				after = k;
			}
		}
		CHECK(saw_clear, "el UNI 3 se apagó antes de pedir la máscara mgmt");
		CHECK(saw_capture && after > 0, "se intentó la máscara mgmt y falló");
		(void)after;
	}

	g_cap.arm = 0;
	onu_hw_ioctl_close(&hw);
	unlink(path);
}

/* El hw real no expone ninguna operación de TX ni de láser. */
static void test_no_tx_surface(void)
{
	/* 14 punteros: ctx + 13 ops. lct_setup programa la excepción LAN→CPU, no el TX. */
	_Static_assert(sizeof(struct onu_hw) == 14 * sizeof(void *),
		       "struct onu_hw cambió: revisar que no agregue control de TX/láser");
	CHECK(1, "ok");
}

int main(int argc, char **argv)
{
	const char *tmp = getenv("TMPDIR");

	if (argc != 2) {
		fprintf(stderr, "uso: phase1b <custom.ini>\n");
		return 2;
	}
	g_ini = argv[1];
	snprintf(g_dir, sizeof g_dir, "%s/omcid_1b.XXXXXX", tmp && *tmp ? tmp : "build");
	if (!mkdtemp(g_dir)) {
		perror("mkdtemp");
		return 2;
	}
	test_identity_parse();
	test_identity_prod_shape();
	test_start_full();
	test_sw_valid();
	test_start_line();
	test_start_absent_invalid();
	test_hw_failure();
	test_identity_failure_continues();
	test_identity_respawn();
	test_gpe_ll_enable();
	test_ll_ioctl_payload();
	test_lct_ioctl_payload();
	test_marker_and_respawn();
	test_want_line_off();
	test_rerange();
	test_serve();
	test_no_tx_surface();
	{
		char cmd[200];

		snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
		if (system(cmd) != 0)
			fprintf(stderr, "no se pudo limpiar %s\n", g_dir);
	}
	if (g_fails) {
		fprintf(stderr, "phase1b: %d fallas\n", g_fails);
		return 1;
	}
	printf("phase1b: ok\n");
	return 0;
}
