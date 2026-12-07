/* SPDX-License-Identifier: GPL-2.0-only */
#include "identity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
static char logbuf[2048];

static void check(int cond, const char *expr, int line)
{
	if (!cond) {
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
		failures++;
	}
}

#define CHECK(c) check((c), #c, __LINE__)

static void on_log(int pri, const char *msg)
{
	size_t n;
	size_t m;

	(void)pri;
	n = strlen(logbuf);
	m = strlen(msg);
	if (n + m + 2 >= sizeof(logbuf))
		return;
	memcpy(logbuf + n, msg, m);
	logbuf[n + m] = '\n';
	logbuf[n + m + 1] = '\0';
}

static void reset_log(void)
{
	logbuf[0] = '\0';
}

static void norm_ok(enum id_field f, const char *in, const char *expect)
{
	char out[ID_NORM_MAX];

	CHECK(id_normalize(f, in, out, sizeof(out)) == 0);
	CHECK(strcmp(out, expect) == 0);
}

static void norm_bad(enum id_field f, const char *in)
{
	char out[ID_NORM_MAX];

	out[0] = 'X';
	CHECK(id_normalize(f, in, out, sizeof(out)) != 0);
}

static void test_normalize(void)
{
	char hw14[15];
	char hw15[16];
	char eq20[21];
	char eq21[22];
	char reg36[37];
	char reg37[38];
	char hex72[73];
	int i;

	memset(hw14, 'a', 14);
	hw14[14] = '\0';
	memset(hw15, 'a', 15);
	hw15[15] = '\0';
	memset(eq20, 'e', 20);
	eq20[20] = '\0';
	memset(eq21, 'e', 21);
	eq21[21] = '\0';
	memset(reg36, 'R', 36);
	reg36[36] = '\0';
	memset(reg37, 'R', 37);
	reg37[37] = '\0';
	for (i = 0; i < 72; i++)
		hex72[i] = 'a';
	hex72[72] = '\0';

	norm_ok(ID_SERIAL, "abcd12345678", "ABCD12345678");
	norm_ok(ID_SERIAL, "ABCD1234abcd", "ABCD1234ABCD");
	norm_bad(ID_SERIAL, "ABC12345678");
	norm_bad(ID_SERIAL, "AB1D12345678");
	norm_bad(ID_SERIAL, "123412345678");
	norm_bad(ID_SERIAL, "ABCD1234567G");
	norm_bad(ID_SERIAL, "");

	norm_ok(ID_PLOAM_PASSWORD, "s3cret", "73336372657400000000");
	norm_ok(ID_PLOAM_PASSWORD, "1234567890", "31323334353637383930");
	norm_ok(ID_PLOAM_PASSWORD,
		"0x31 0x32 0x33 0x34 0x35 0x36 0x37 0x38 0x39 0x30",
		"31323334353637383930");
	norm_ok(ID_PLOAM_PASSWORD, "AABBCCDDEEFF00112233", "aabbccddeeff00112233");
	norm_bad(ID_PLOAM_PASSWORD, "");
	norm_bad(ID_PLOAM_PASSWORD, "too-long-pw");
	norm_bad(ID_PLOAM_PASSWORD, "bad\n");
	/* A single 0xHH token is ASCII, not a 10-byte list. */
	norm_ok(ID_PLOAM_PASSWORD, "0x31", "30783331000000000000");
	norm_bad(ID_PLOAM_PASSWORD, "aabbccddeeff0011223");

	{
		char expect[73];

		for (i = 0; i < 36; i++) {
			expect[i * 2] = '5';
			expect[i * 2 + 1] = '2';
		}
		expect[72] = '\0';
		norm_ok(ID_REGISTRATION_ID, reg36, expect);
	}
	norm_ok(ID_REGISTRATION_ID, hex72, hex72);
	norm_bad(ID_REGISTRATION_ID, reg37);
	norm_bad(ID_REGISTRATION_ID, "");

	norm_ok(ID_VENDOR_ID, "ABCD", "ABCD");
	norm_ok(ID_VENDOR_ID, "A B!", "A B!");
	norm_ok(ID_VENDOR_ID, "ZM", "ZM");
	norm_ok(ID_VENDOR_ID, "Z", "Z");
	norm_ok(ID_VENDOR_ID, "ABC", "ABC");
	norm_bad(ID_VENDOR_ID, "");
	norm_bad(ID_VENDOR_ID, "ABCDE");

	norm_ok(ID_HW_VERSION, hw14, hw14);
	norm_bad(ID_HW_VERSION, hw15);
	norm_bad(ID_HW_VERSION, "");
	norm_ok(ID_EQUIPMENT_ID, eq20, eq20);
	norm_bad(ID_EQUIPMENT_ID, eq21);
	norm_ok(ID_SW_VERSION0, "IMG", "IMG");
	norm_bad(ID_SW_VERSION1, hw15);

	norm_ok(ID_OMCC_VERSION, "0xA0", "a0");
	norm_ok(ID_OMCC_VERSION, "a0", "a0");
	norm_ok(ID_OMCC_VERSION, "ff", "ff");
	norm_ok(ID_OMCC_VERSION, "0", "00");
	norm_bad(ID_OMCC_VERSION, "160");
	norm_bad(ID_OMCC_VERSION, "0x100");
	norm_bad(ID_OMCC_VERSION, "");

	norm_ok(ID_SW_ACTIVE, "0", "0");
	norm_ok(ID_SW_COMMITTED, "1", "1");
	norm_bad(ID_SW_ACTIVE, "2");
	norm_bad(ID_SW_ACTIVE, "01");
	norm_bad(ID_SW_COMMITTED, "true");

	norm_ok(ID_MAC_HOST, "02:00:00:00:AA:10", "02:00:00:00:aa:10");
	norm_bad(ID_MAC_HOST, "2:00:00:00:00:10");
	norm_bad(ID_MAC_LCT, "02:00:00:00:00:10:11");
	norm_bad(ID_MAC_LCT, "01:00:5e:00:00:01");   /* multicast */
	norm_bad(ID_MAC_HOST, "ff:ff:ff:ff:ff:ff");  /* broadcast */
	norm_bad(ID_MAC_HOST, "00:00:00:00:00:00");  /* zero */
	norm_bad(ID_MAC_LCT, "33:33:00:00:00:01");   /* ipv6 multicast */
	norm_ok(ID_MAC_LCT, "00:00:00:00:00:01", "00:00:00:00:00:01");
	norm_bad(ID_MAC_LCT, "");
}

/* UCI vendor_id=ZM is the production one. It used to be ignored because 4 characters were required. */
static void test_vendor_one_to_four(void)
{
	struct gpon_id id;
	char file[1024];
	const char *env =
		"ont_serial=abcd12345678\n"
		"ont_password=1234567890\n";
	const char *uci = "gpon.identity.vendor_id='ZM'\n";

	reset_log();
	id_load_factory_text(&id, env, NULL, NULL);
	CHECK(!id.v[ID_VENDOR_ID].present);
	id_apply_uci_text(&id, uci);
	CHECK(!id.ignored[ID_VENDOR_ID]);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "ZM") == 0);
	CHECK(id.v[ID_VENDOR_ID].source == ID_SRC_UCI);
	CHECK(strstr(logbuf, "invalid UCI vendor_id") == NULL);
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "vendor_id=ZM\n") != NULL);

	reset_log();
	id_apply_uci_text(&id, "gpon.identity.vendor_id='ABCDE'\n");
	CHECK(id.ignored[ID_VENDOR_ID]);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "ZM") == 0);
	CHECK(strstr(logbuf, "ignoring invalid UCI vendor_id") != NULL);

	reset_log();
	id_apply_uci_text(&id, "gpon.identity.vendor_id='Z'\n");
	CHECK(!id.ignored[ID_VENDOR_ID]);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "Z") == 0);
	CHECK(id.v[ID_VENDOR_ID].source == ID_SRC_UCI);
}

static void test_vendor_derived(void)
{
	struct gpon_id id;

	id_reset(&id);
	id_apply_uci_text(&id, "gpon.identity.serial='ABCD12345678'\n");
	id_derive_vendor(&id);
	CHECK(id.v[ID_VENDOR_ID].present && strcmp(id.v[ID_VENDOR_ID].text, "ABCD") == 0);
	id_apply_uci_text(&id, "gpon.identity.vendor_id='ZM'\n");
	id_derive_vendor(&id);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "ZM") == 0);
}

static void test_merge(void)
{
	struct gpon_id id;
	char file[2048];
	char json[4096];
	char macs[128];
	char again[4096];
	const char *env =
		"gSerial=ZZZZ00000000\n"
		"nSerial=YYYY00000000\n"
		"ont_serial=abcd12345678\n"
		"ont_password=0x31 0x32 0x33 0x34 0x35 0x36 0x37 0x38 0x39 0x30\n"
		"vendor_id=WXYZ\n"
		"hw_version=TOO-LONG-VERSION!\n"
		"ont_version=FROM-ONT\n"
		"image0_version=IMG0\n"
		"image1_version=IMG1\n"
		"committed_image=0\n"
		"ethaddr=00:11:22:33:FF:55\n"
		"omci_loid=placeholder\n";
	const char *mtd =
		"dev:    size   erasesize  name\n"
		"mtd2: 00740000 00010000 \"image0\"\n"
		"mtd3: 00800000 00010000 \"linux\"\n";
	const char *uci =
		"gpon.identity=identity\n"
		"gpon.identity.serial='ZZZZDEADBEEF'\n"
		"gpon.identity.ploam_password=''\n"
		"gpon.identity.equipment_id='A\"B'\n"
		"gpon.identity.hw_version='bad because this is longer than fourteen'\n"
		"gpon.identity.mac_host='02:00:00:00:00:22'\n"
		"gpon.identity.not_a_field='nope'\n";

	reset_log();
	id_load_factory_text(&id, env, mtd, NULL);
	CHECK(id.v[ID_SERIAL].present);
	CHECK(strcmp(id.v[ID_SERIAL].text, "ABCD12345678") == 0);
	CHECK(id.v[ID_SERIAL].source == ID_SRC_FACTORY);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "31323334353637383930") == 0);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "WXYZ") == 0);
	/* hw_version invalid, ont_version fills it. gSerial is not the serial. */
	CHECK(strcmp(id.v[ID_HW_VERSION].text, "FROM-ONT") == 0);
	CHECK(strstr(logbuf, "ZZZZ00000000") == NULL);
	CHECK(strstr(logbuf, "YYYY00000000") == NULL);
	CHECK(strcmp(id.v[ID_SW_VERSION0].text, "IMG0") == 0);
	CHECK(strcmp(id.v[ID_SW_COMMITTED].text, "0") == 0);
	/* image0 partition present => slot 1 is running, not committed 0. */
	CHECK(strcmp(id.v[ID_SW_ACTIVE].text, "1") == 0);
	CHECK(strcmp(id.v[ID_MAC_LCT].text, "00:11:22:33:ff:55") == 0);
	CHECK(strcmp(id.v[ID_MAC_HOST].text, "00:11:22:33:01:55") == 0);
	CHECK(strstr(logbuf, "hw_version") != NULL);

	reset_log();
	id_apply_uci_text(&id, uci);
	CHECK(strcmp(id.v[ID_SERIAL].text, "ZZZZDEADBEEF") == 0);
	CHECK(id.v[ID_SERIAL].source == ID_SRC_UCI);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "31323334353637383930") == 0);
	CHECK(id.v[ID_PLOAM_PASSWORD].source == ID_SRC_FACTORY);
	CHECK(id.ignored[ID_HW_VERSION]);
	CHECK(strcmp(id.v[ID_HW_VERSION].text, "FROM-ONT") == 0);
	CHECK(id.v[ID_HW_VERSION].source == ID_SRC_FACTORY);
	CHECK(strcmp(id.v[ID_EQUIPMENT_ID].text, "A\"B") == 0);
	CHECK(strcmp(id.v[ID_MAC_HOST].text, "02:00:00:00:00:22") == 0);
	CHECK(id.v[ID_MAC_HOST].source == ID_SRC_UCI);
	CHECK(id.v[ID_MAC_LCT].source == ID_SRC_FACTORY);
	CHECK(strstr(logbuf, "bad because") == NULL);
	CHECK(strstr(logbuf, "ignoring invalid UCI hw_version") != NULL);
	CHECK(strstr(logbuf, "ignoring unknown UCI not_a_field") != NULL);

	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "serial=ZZZZDEADBEEF\n") != NULL);
	CHECK(strstr(file, "ploam_password=31323334353637383930\n") != NULL);
	CHECK(strstr(file, "equipment_id=A\"B\n") != NULL);
	CHECK(strstr(file, "gSerial") == NULL);
	CHECK(strstr(file, "ZZZZ00000000") == NULL);
	CHECK(strstr(file, "omci_loid") == NULL);
	CHECK(strstr(file, "registration_id=") == NULL);
	CHECK(id_render_json(&id, json, sizeof(json)) == 0);
	CHECK(strstr(json, "\"ploam_password\": \"********\"") != NULL);
	CHECK(strstr(json, "31323334353637383930") == NULL);
	CHECK(strstr(json, "1234567890") == NULL);
	CHECK(strstr(json, "\"serial\": \"ZZZZDEADBEEF\"") != NULL);
	CHECK(strstr(json, "\"hw_version\": \"FROM-ONT\"") != NULL);
	CHECK(strstr(json, "\"equipment_id\": \"A\\\"B\"") != NULL);
	CHECK(strstr(json, "\"serial\": \"uci\"") != NULL);
	CHECK(strstr(json, "\"ploam_password\": \"factory\"") != NULL);
	CHECK(strstr(json, "\"ignored\": [\"hw_version\"]") != NULL);
	CHECK(id_render_json(&id, again, sizeof(again)) == 0);
	CHECK(strcmp(json, again) == 0);

	CHECK(id_render_mac_lines(&id, macs, sizeof(macs)) == 0);
	CHECK(strcmp(macs, "host=02:00:00:00:00:22\n") == 0);
	CHECK(strstr(macs, "ff:55") == NULL);
}

static void test_invalid_override_keeps_factory(void)
{
	struct gpon_id id;
	char file[1024];
	const char *secret = "s3cret-too-long";

	reset_log();
	id_load_factory_text(&id, "ont_serial=ABCD12345678\nont_password=s3cret\n",
			     NULL, NULL);
	id_apply_uci(&id, ID_SERIAL, "not a serial");
	id_apply_uci(&id, ID_PLOAM_PASSWORD, secret);
	CHECK(strcmp(id.v[ID_SERIAL].text, "ABCD12345678") == 0);
	CHECK(id.v[ID_SERIAL].source == ID_SRC_FACTORY);
	CHECK(id.ignored[ID_SERIAL]);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "73336372657400000000") == 0);
	CHECK(id.ignored[ID_PLOAM_PASSWORD]);
	CHECK(strstr(logbuf, secret) == NULL);
	CHECK(strstr(logbuf, "not a serial") == NULL);
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, secret) == NULL);
	CHECK(strstr(file, "not a serial") == NULL);
}

static void test_empty_uci_is_factory(void)
{
	struct gpon_id id;

	id_load_factory_text(&id, "ont_serial=ABCD12345678\n", NULL, NULL);
	id_apply_uci_text(&id, "gpon.identity.serial=''\n");
	CHECK(id.v[ID_SERIAL].source == ID_SRC_FACTORY);
	CHECK(!id.ignored[ID_SERIAL]);
}

static void test_slots_and_cmdline(void)
{
	struct gpon_id id;
	const char *both =
		"mtd2: 00000000 00010000 \"image0\"\n"
		"mtd3: 00000000 00010000 \"image1\"\n";

	id_load_factory_text(&id, "committed_image=1\n",
			     "mtd3: 00000000 00010000 \"image1\"\n", NULL);
	CHECK(strcmp(id.v[ID_SW_ACTIVE].text, "0") == 0);
	CHECK(strcmp(id.v[ID_SW_COMMITTED].text, "1") == 0);

	id_load_factory_text(&id, "committed_image=0\n", both, NULL);
	CHECK(strcmp(id.v[ID_SW_ACTIVE].text, "0") == 0);

	id_load_factory_text(&id, "", NULL,
			     "root=/dev/mtdblock2 ethaddr=02:00:00:00:10:20 machtype=SFP\n");
	CHECK(strcmp(id.v[ID_MAC_LCT].text, "02:00:00:00:10:20") == 0);
	CHECK(strcmp(id.v[ID_MAC_HOST].text, "02:00:00:00:12:20") == 0);

	id_load_factory_text(&id, "ethaddr=02:00:00:00:00:01\n", NULL,
			     "ethaddr=02:00:00:00:10:20\n");
	CHECK(strcmp(id.v[ID_MAC_LCT].text, "02:00:00:00:00:01") == 0);
}

static void test_uci_escape_and_overlong(void)
{
	struct gpon_id id;
	char *big;
	size_t n;

	reset_log();
	id_reset(&id);
	id_apply_uci_text(&id, "gpon.identity.equipment_id='ab'\\''c'\n");
	CHECK(id.v[ID_EQUIPMENT_ID].present);
	CHECK(strcmp(id.v[ID_EQUIPMENT_ID].text, "ab'c") == 0);

	n = strlen("gpon.identity.ploam_password=") + 300;
	big = calloc(1, n + 2);
	CHECK(big != NULL);
	if (big) {
		size_t pn = strlen("gpon.identity.ploam_password=");

		memset(big, 'A', n);
		memcpy(big, "gpon.identity.ploam_password=", pn);
		big[n] = '\n';
		big[n + 1] = '\0';
		reset_log();
		id_reset(&id);
		id_apply_uci_text(&id, big);
		CHECK(id.ignored[ID_PLOAM_PASSWORD]);
		CHECK(!id.v[ID_PLOAM_PASSWORD].present);
		CHECK(strstr(logbuf, "AAAA") == NULL);
		CHECK(strstr(logbuf, "ignoring invalid UCI ploam_password") != NULL);
		free(big);
	}
}

static void test_factory_overlong_and_stream(void)
{
	struct gpon_id a, b;
	char *big;
	FILE *fp;
	size_t n;
	const char *tail = "vendor_id=ABCD\n";

	n = strlen("ont_password=") + 400;
	big = calloc(1, n + strlen(tail) + 2);
	CHECK(big != NULL);
	if (!big)
		return;
	memset(big, 'B', n);
	memcpy(big, "ont_password=", 13);
	big[n] = '\n';
	memcpy(big + n + 1, tail, strlen(tail) + 1);
	reset_log();
	id_load_factory_text(&a, big, NULL, NULL);
	CHECK(!a.v[ID_PLOAM_PASSWORD].present);
	CHECK(strcmp(a.v[ID_VENDOR_ID].text, "ABCD") == 0);
	CHECK(strstr(logbuf, "BBBB") == NULL);
	CHECK(strstr(logbuf, "ploam_password") != NULL);

	fp = fmemopen(big, strlen(big), "r");
	CHECK(fp != NULL);
	if (fp) {
		CHECK(id_load_factory_stream(&b, fp, NULL, NULL) == 0);
		fclose(fp);
		CHECK(!b.v[ID_PLOAM_PASSWORD].present);
		CHECK(strcmp(b.v[ID_VENDOR_ID].text, "ABCD") == 0);
	}
	free(big);
}

static void test_ranging_and_mode(void)
{
	char msg[160];
	char path[] = "/tmp/gpon-identity-test-XXXXXX";
	int fd;
	struct stat st;
	const char *old =
		"serial=ABCD12345678\n"
		"ploam_password=31323334353637383930\n"
		"vendor_id=ABCD\n";
	const char *same = old;
	const char *changed =
		"serial=ABCD12345679\n"
		"ploam_password=ffffffffffffffffffffffffffff\n"
		"vendor_id=WXYZ\n";

	CHECK(id_ranging_notice(NULL, changed, msg, sizeof(msg)) == 0);
	CHECK(id_ranging_notice("", changed, msg, sizeof(msg)) == 0);
	CHECK(id_ranging_notice(same, old, msg, sizeof(msg)) == 0);
	CHECK(id_ranging_notice(old, changed, msg, sizeof(msg)) == 1);
	CHECK(strcmp(msg, "re-ranging required: serial ploam_password changed; not triggered") == 0);
	CHECK(strstr(msg, "31323334353637383930") == NULL);
	CHECK(strstr(msg, "ffff") == NULL);
	/* vendor_id is OMCI-only: no re-range notice by itself. */
	CHECK(id_ranging_notice(old,
				"serial=ABCD12345678\nploam_password=31323334353637383930\nvendor_id=WXYZ\n",
				msg, sizeof(msg)) == 0);

	fd = mkstemp(path);
	CHECK(fd >= 0);
	if (fd >= 0) {
		close(fd);
		unlink(path);
		CHECK(id_write_file(path, old) == 0);
		CHECK(stat(path, &st) == 0);
		CHECK((st.st_mode & 0777) == 0600);
		unlink(path);
	}
}

/* Stick 2 has no ont_serial/ont_password. nSerial/nPassword fill those
 * fields; gSerial does not. ont_* present (even invalid) blocks the fallback. */
/* image0_is_valid / image1_is_valid from the env. If missing, the file says 0. */
static void test_image_is_valid(void)
{
	struct gpon_id id;
	char file[2048];
	char json[4096];

	reset_log();
	id_load_factory_text(&id, "image0_is_valid=1\nimage1_is_valid=0\n", NULL, NULL);
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "sw_valid0=1\n") != NULL);
	CHECK(strstr(file, "sw_valid1=0\n") != NULL);
	CHECK(id_render_json(&id, json, sizeof(json)) == 0);
	CHECK(strstr(json, "\"sw_valid0\": \"1\"") != NULL);
	CHECK(strstr(json, "\"sw_valid1\": \"0\"") != NULL);
	CHECK(strstr(json, "\"sw_valid0\": \"factory\"") != NULL);

	id_load_factory_text(&id, "committed_image=0\n", NULL, NULL);
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "sw_valid0=0\n") != NULL);
	CHECK(strstr(file, "sw_valid1=0\n") != NULL);

	reset_log();
	id_load_factory_text(&id, "image0_is_valid=2\nimage1_is_valid=yes\n", NULL, NULL);
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "sw_valid0=0\n") != NULL);
	CHECK(strstr(file, "sw_valid1=0\n") != NULL);
	CHECK(strstr(logbuf, "sw_valid0") != NULL);
	CHECK(strstr(logbuf, "sw_valid1") != NULL);
	CHECK(strstr(logbuf, "yes") == NULL);

	id_load_factory_text(&id, "image0_is_valid=0\nimage1_is_valid=0\n", NULL, NULL);
	id_apply_uci_text(&id, "gpon.identity.sw_valid0='1'\n");
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "sw_valid0=1\n") != NULL);
	CHECK(strstr(file, "sw_valid1=0\n") != NULL);
	CHECK(id_render_json(&id, json, sizeof(json)) == 0);
	CHECK(strstr(json, "\"sw_valid0\": \"uci\"") != NULL);
	CHECK(strstr(json, "\"sw_valid1\": \"factory\"") != NULL);

	/* An empty override does not overwrite the factory 0 nor invent anything else. */
	id_apply_uci_text(&id, "gpon.identity.sw_valid0=''\n");
	CHECK(id_render_file(&id, file, sizeof(file)) == 0);
	CHECK(strstr(file, "sw_valid0=1\n") != NULL);
}

static void test_n_fallback(void)
{
	struct gpon_id id, streamed;
	FILE *fp;
	char *big;
	size_t n;
	const char *stick2 =
		"gSerial=ZZZZ00000000\n"
		"nSerial=yyyy00000001\n"
		"nPassword=0x31 0x32 0x33 0x34 0x35 0x36 0x37 0x38 0x39 0x30\n";
	const char *zeros =
		"nSerial=YYYY00000002\n"
		"nPassword=0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00\n";

	reset_log();
	id_load_factory_text(&id, stick2, NULL, NULL);
	CHECK(id.v[ID_SERIAL].present);
	CHECK(strcmp(id.v[ID_SERIAL].text, "YYYY00000001") == 0);
	CHECK(id.v[ID_SERIAL].source == ID_SRC_FACTORY);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "31323334353637383930") == 0);
	CHECK(id.v[ID_PLOAM_PASSWORD].source == ID_SRC_FACTORY);
	CHECK(strstr(logbuf, "ZZZZ00000000") == NULL);
	CHECK(strstr(logbuf, "yyyy00000001") == NULL);
	CHECK(strstr(logbuf, "31323334") == NULL);

	fp = fmemopen((void *)stick2, strlen(stick2), "r");
	CHECK(fp != NULL);
	if (fp) {
		CHECK(id_load_factory_stream(&streamed, fp, NULL, NULL) == 0);
		fclose(fp);
		CHECK(strcmp(streamed.v[ID_SERIAL].text, "YYYY00000001") == 0);
		CHECK(strcmp(streamed.v[ID_PLOAM_PASSWORD].text,
			     "31323334353637383930") == 0);
	}

	/* Ten 0x00 bytes are not omitted. The stock firmware would pass them to gtccs if they were in
	 * UCI; the driver copies them. They are not "no password". */
	reset_log();
	id_load_factory_text(&id, zeros, NULL, NULL);
	CHECK(strcmp(id.v[ID_SERIAL].text, "YYYY00000002") == 0);
	CHECK(id.v[ID_PLOAM_PASSWORD].present);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "00000000000000000000") == 0);

	reset_log();
	id_load_factory_text(&id,
		"ont_serial=ABCD12345678\n"
		"ont_password=s3cret\n"
		"nSerial=YYYY00000001\n"
		"nPassword=0x00 0x11 0x22 0x33 0x44 0x55 0x66 0x77 0x88 0x99\n"
		"gSerial=ZZZZ00000000\n",
		NULL, NULL);
	CHECK(strcmp(id.v[ID_SERIAL].text, "ABCD12345678") == 0);
	CHECK(strcmp(id.v[ID_PLOAM_PASSWORD].text, "73336372657400000000") == 0);
	CHECK(strstr(logbuf, "YYYY00000001") == NULL);
	CHECK(strstr(logbuf, "001122") == NULL);
	CHECK(strstr(logbuf, "ZZZZ") == NULL);

	reset_log();
	id_load_factory_text(&id, "gSerial=ZZZZ00000000\n", NULL, NULL);
	CHECK(!id.v[ID_SERIAL].present);
	CHECK(!id.v[ID_PLOAM_PASSWORD].present);
	CHECK(strstr(logbuf, "ZZZZ") == NULL);

	reset_log();
	id_load_factory_text(&id,
		"ont_serial=not-a-serial\n"
		"ont_password=this-password-is-way-too-long\n"
		"nSerial=YYYY00000001\n"
		"nPassword=0x31 0x32 0x33 0x34 0x35 0x36 0x37 0x38 0x39 0x30\n",
		NULL, NULL);
	CHECK(!id.v[ID_SERIAL].present);
	CHECK(!id.v[ID_PLOAM_PASSWORD].present);
	CHECK(strstr(logbuf, "ignoring invalid factory serial") != NULL);
	CHECK(strstr(logbuf, "ignoring invalid factory ploam_password") != NULL);
	CHECK(strstr(logbuf, "not-a-serial") == NULL);
	CHECK(strstr(logbuf, "YYYY00000001") == NULL);
	CHECK(strstr(logbuf, "way-too-long") == NULL);
	CHECK(strstr(logbuf, "31323334") == NULL);

	n = strlen("nSerial=") + 250;
	big = calloc(1, n + 32);
	CHECK(big != NULL);
	if (!big)
		return;
	memset(big, 'C', n);
	memcpy(big, "nSerial=", 8);
	big[n] = '\n';
	memcpy(big + n + 1, "vendor_id=ABCD\n", 16);
	reset_log();
	id_load_factory_text(&id, big, NULL, NULL);
	CHECK(!id.v[ID_SERIAL].present);
	CHECK(strcmp(id.v[ID_VENDOR_ID].text, "ABCD") == 0);
	CHECK(strstr(logbuf, "CCCC") == NULL);
	CHECK(strstr(logbuf, "ignoring invalid factory serial") != NULL);
	free(big);
}

static void test_registration_change_notice(void)
{
	char msg[160];

	CHECK(id_ranging_notice("registration_id=aa\n", "registration_id=bb\n",
				msg, sizeof(msg)) == 1);
	CHECK(strstr(msg, "registration_id") != NULL);
	CHECK(strstr(msg, "aa") == NULL);
	CHECK(strstr(msg, "bb") == NULL);
}

int main(void)
{
	id_set_log_hook(on_log);
	test_normalize();
	test_vendor_one_to_four();
	test_vendor_derived();
	test_merge();
	test_invalid_override_keeps_factory();
	test_empty_uci_is_factory();
	test_slots_and_cmdline();
	test_uci_escape_and_overlong();
	test_factory_overlong_and_stream();
	test_ranging_and_mode();
	test_image_is_valid();
	test_n_fallback();
	test_registration_change_notice();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
