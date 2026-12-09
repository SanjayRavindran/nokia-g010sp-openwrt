/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "devio.h"
#include "page_apply.h"
#include "sff8472.h"
#include "sfp_cfg.h"
#include "sfp_log.h"

#ifndef LINUX
#define LINUX 1
#endif
#include "drv_onu_event_interface.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Driver 4.5.0 copies these sizes from the ioctl table, not the size
 * encoded in the factory command (GPE cmds say 20, dying gasp says 20). */
_Static_assert(sizeof(struct gpe_capability) == 24, "gpe capability");
_Static_assert(sizeof(struct gpe_eport_create) == 24, "gpe eport out");
_Static_assert(sizeof(struct gpe_egress_port) == 8, "gpe port in");
_Static_assert(offsetof(struct gpe_capability, max_gpix) == 4, "word +4");
_Static_assert(offsetof(struct gpe_egress_port, is_uni) == 4, "is_uni");
_Static_assert(offsetof(struct gpe_eport_create, is_uni) == 4, "eport is_uni");
_Static_assert(sizeof(struct gtc_dgasp_msg) == 16, "dying gasp");
_Static_assert(offsetof(struct gtc_dgasp_msg, dying_gasp_auto) == 12, "dg auto");
_Static_assert(sizeof(struct onu_event_mask) == 4, "event mask");
_Static_assert(sizeof(struct ploam_state_data_get) == 12, "ploam");
_Static_assert(sizeof(struct onu_fifo_data) == SFP_ONU_FIFO_BYTES, "onu fifo");

static int g_fail;

void sfp_log_open(void)
{
}

void sfp_log_close(void)
{
}

void sfp_log(int priority, const char *fmt, ...)
{
	(void)priority;
	(void)fmt;
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		g_fail++; \
	} \
} while (0)

static uint8_t sum_of(const uint8_t *p, int n)
{
	uint8_t s = 0;
	int i;

	for (i = 0; i < n; i++)
		s = (uint8_t)(s + p[i]);
	return s;
}

static uint32_t mips_ioc(unsigned dir, unsigned type, unsigned nr, unsigned size)
{
	return (dir << 29) | (size << 16) | (type << 8) | nr;
}

static void test_ioc_numbers(void)
{
	CHECK(mips_ioc(4, 'S', 0, 0x104) == SFP_EEPROM_IOC_SET_IMAGE);
	CHECK(mips_ioc(6, 'S', 1, 0x104) == SFP_EEPROM_IOC_GET_IMAGE);
	CHECK(mips_ioc(4, 'S', 2, 1) == SFP_EEPROM_IOC_SET_ADDR);
	CHECK(mips_ioc(2, 'S', 3, 1) == SFP_EEPROM_IOC_GET_ADDR);
	CHECK(mips_ioc(4, 'S', 4, 4) == SFP_EEPROM_IOC_WP_SET);
	CHECK(mips_ioc(4, 'S', 5, 4) == SFP_EEPROM_IOC_WP_CLEAR);
	CHECK(mips_ioc(6, 'S', 6, 0x104) == SFP_EEPROM_IOC_WR_SEEN);
	CHECK(mips_ioc(6, 'S', 7, 0x104) == SFP_EEPROM_IOC_RD_SEEN);
	CHECK(mips_ioc(1, 'S', 8, 0) == SFP_EEPROM_IOC_CURRENT);
	CHECK(mips_ioc(4, 'S', 9, 0x104) == SFP_EEPROM_IOC_SET_WP);
	CHECK(mips_ioc(6, 'S', 10, 0x104) == SFP_EEPROM_IOC_GET_WP);
	CHECK(mips_ioc(4, 'S', 11, 4) == SFP_EEPROM_IOC_MASKED_SET);
	CHECK(mips_ioc(4, 'S', 12, 1) == SFP_EEPROM_IOC_PROC_EN);

	CHECK(mips_ioc(2, 203, 3, 2) == SFP_IOC_LASER_TEMP);
	CHECK(mips_ioc(2, 203, 10, 4) == SFP_IOC_VCC);
	CHECK(mips_ioc(2, 207, 13, 0x18) == SFP_IOC_TX_STATUS);
	CHECK(mips_ioc(2, 207, 12, 0x20) == SFP_IOC_RX_STATUS);
	CHECK(mips_ioc(2, 205, 5, 12) == SFP_IOC_BERT_STATUS);
	CHECK(mips_ioc(1, 207, 6, 0) == SFP_IOC_TX_ENABLE);
	CHECK(mips_ioc(1, 207, 7, 0) == SFP_IOC_TX_DISABLE);
	CHECK(mips_ioc(2, 220, 0, 16) == SFP_IOC_OPTIC_FIFO);
	CHECK(mips_ioc(4, 220, 1, 4) == SFP_IOC_OPTIC_SET);
	CHECK(mips_ioc(4, 2, 0xc9, 4) == SFP_IOC_ONU_ENABLE);
	CHECK(mips_ioc(2, 2, 0xc8, 8) == SFP_IOC_ONU_FIFO);
	CHECK(mips_ioc(2, 6, 4, 12) == SFP_IOC_PLOAM_STATE);
	CHECK(mips_ioc(4, 3, 7, 20) == SFP_IOC_DG_SET);
	CHECK(mips_ioc(2, 3, 8, 20) == SFP_IOC_DG_GET);
	CHECK(mips_ioc(4, 4, 0x6b, 20) == SFP_IOC_GPE_WR);
	CHECK(mips_ioc(2, 4, 0x6c, 20) == SFP_IOC_GPE_RD);
	CHECK(mips_ioc(4, 1, 15, 4) == SFP_IOC_ONU15);
}

static void test_checksum(void)
{
	uint8_t img[SFF_EE_SIZE];
	int i;

	memset(img, 0, sizeof img);
	for (i = 0; i < 63; i++)
		img[i] = 1;
	for (i = 64; i < 95; i++)
		img[i] = 2;
	img[63] = 0xaa;
	img[95] = 0xbb;
	sff_checksum(img, 1);
	CHECK(img[63] == 63);
	CHECK(img[95] == (uint8_t)(31 * 2));
	CHECK(img[63] != 0xaa);

	memset(img, 0, sizeof img);
	for (i = 0; i < 95; i++)
		img[i] = 1;
	img[63] = 5;
	sff_checksum(img, 0);
	CHECK(img[63] == 5);
	CHECK(img[95] == 99);

	memset(img, 0, sizeof img);
	img[0] = 200;
	img[1] = 200;
	sff_checksum(img, 1);
	CHECK(img[63] == (uint8_t)(400 & 0xff));
}

static size_t k_strlen(const uint8_t *s, size_t n)
{
	size_t i;
	size_t size = 0;

	for (i = 0; i < n; i++) {
		if (s[i] != ' ' && s[i] != '\0')
			size = i + 1;
	}
	return size;
}

static int k_match(const char *qs, const uint8_t *s, size_t n)
{
	size_t len = k_strlen(s, n);

	if (strlen(qs) != len)
		return 0;
	return memcmp(qs, s, len) == 0;
}

static void test_default_image(void)
{
	struct sfp_cfg cfg;
	uint8_t a0[SFF_EE_SIZE];
	uint8_t a2[SFF_EE_SIZE];
	uint8_t wp0[SFF_EE_SIZE];
	uint8_t wp1[SFF_EE_SIZE];
	uint8_t cache = 0;
	static const uint8_t thr[40] = {
		0x55, 0x00, 0xd8, 0x00, 0x4b, 0x00, 0xec, 0x00,
		0x8d, 0xcc, 0x74, 0x04, 0x87, 0x5a, 0x7a, 0x76,
		0x75, 0x30, 0x00, 0x00, 0x61, 0xa8, 0x00, 0x00,
		0x4e, 0x20, 0x13, 0x88, 0x4e, 0x20, 0x13, 0x88,
		0x07, 0xcb, 0x00, 0x0a, 0x03, 0xe8, 0x00, 0x14,
	};

	sfp_cfg_init(&cfg);
	CHECK(cfg.host_quirk == 0);	/* R3b A5: off by default */
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("ALCL", a0 + 20, 16) && k_match("G-010S-P", a0 + 40, 16));
	CHECK(!k_match("HUAWEI", a0 + 20, 16));
	CHECK(a0[92] == 0x68 && (a0[92] & 0x04) == 0);	/* R3b A1 */
	CHECK(a0[63] == sum_of(a0, 63) && a0[95] == sum_of(a0 + 64, 31));
	cfg.host_quirk = 1;
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(a0[0] == 0x03 && a0[1] == 0x04 && a0[2] == 0x01);
	CHECK(a0[6] == 0x02);
	CHECK(a0[11] == 0x03);
	CHECK(a0[12] == 10);
	CHECK(a0[14] == 0x28 && a0[15] == 0xff);
	CHECK(a0[65] == 0x1a);
	CHECK(a0[92] == 0x68 && a0[93] == 0xb0 && a0[94] == 0x05);
	CHECK((a0[92] & 0x04) == 0);
	CHECK(a0[63] == sum_of(a0, 63));
	CHECK(a0[95] == sum_of(a0 + 64, 31));
	CHECK(memcmp(a0 + 20, "HUAWEI", 6) == 0);
	CHECK(a0[26] == 0x20 && a0[35] == 0x20);
	CHECK(memcmp(a0 + 40, "MA5671A", 7) == 0);
	CHECK(a0[47] == 0x20);
	CHECK(k_match("HUAWEI", a0 + 20, 16));
	CHECK(k_match("MA5671A", a0 + 40, 16));
	CHECK(memcmp(a2, thr, sizeof thr) == 0);
	CHECK(a2[110] == 0x01);
	CHECK((a2[110] & SFF_SOFT_TX_DISABLE) == 0);
	CHECK(sff_tx_host_write(&cache, a2[110]) == SFF_TX_NONE);
	CHECK(a2[95] == sum_of(a2, 95));

	sff_wp_build(wp0, wp1, 1);
	CHECK(wp0[0] == 0xff && wp0[19] == 0xff && wp0[20] == 0x00);
	CHECK(wp0[35] == 0x00 && wp0[36] == 0xff);
	CHECK(wp0[40] == 0x00 && wp0[55] == 0x00 && wp0[56] == 0x00);
	CHECK(wp0[59] == 0x00 && wp0[60] == 0xff);
	CHECK(wp0[68] == 0x00 && wp0[83] == 0x00 && wp0[84] == 0x00);
	CHECK(wp0[91] == 0x00 && wp0[92] == 0xff);
	CHECK(wp0[96] == 0x00 && wp0[127] == 0x00 && wp0[128] == 0x00);
	CHECK(wp1[0] == 0xff && wp1[109] == 0xff);
	CHECK(wp1[110] == 0x87 && wp1[111] == 0xff && wp1[128] == 0x00);
	CHECK((wp1[110] & SFF_SOFT_TX_DISABLE) == 0);
}

static void test_profiles_and_identity(void)
{
	struct sfp_cfg cfg;
	uint8_t a0[SFF_EE_SIZE];
	uint8_t a2[SFF_EE_SIZE];
	uint8_t wp0[SFF_EE_SIZE];
	uint8_t wp1[SFF_EE_SIZE];
	char hex[SFF_EE_SIZE * 2 + 1];
	unsigned i;

	sfp_cfg_init(&cfg);
	cfg.host_quirk = 0;
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("ALCL", a0 + 20, 16));
	CHECK(k_match("G-010S-P", a0 + 40, 16));
	CHECK(!k_match("HUAWEI", a0 + 20, 16));
	CHECK(a0[6] == 0x02 && a0[12] == 10);

	sfp_cfg_init(&cfg);
	CHECK(sfp_cfg_set(&cfg, "vendor_name", "TEST") == 0);
	CHECK(sfp_cfg_set(&cfg, "vendor_partno", "OTHER") == 0);
	CHECK(sfp_cfg_set(&cfg, "vendor_name", "bad\x01") == 1);
	CHECK(cfg.vendor_name_set == 1);
	CHECK(sfp_cfg_set(&cfg, "falcon_sgmii_mode", "2") == 0);
	CHECK(sfp_cfg_set(&cfg, "datecode", "260101AB") == 0);
	CHECK(sfp_cfg_set(&cfg, "vendor_rev", "TOOLONG") == 1);
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(memcmp(a0 + 20, "TEST", 4) == 0);
	CHECK(a0[24] == 0x20);
	CHECK(memcmp(a0 + 40, "OTHER", 5) == 0);
	CHECK(a0[12] == 25);
	CHECK(a0[6] == 0x02);
	CHECK(memcmp(a0 + 84, "260101AB", 8) == 0);
	CHECK(a0[83] == 0);
	CHECK(a0[56] == 0);
	CHECK(a0[63] == sum_of(a0, 63));

	sfp_cfg_init(&cfg);
	cfg.host_quirk = 1;
	cfg.sync_option = 2;
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(a0[6] == 0x00);
	CHECK(a0[12] == 0x19);
	CHECK(k_match("HUAWEI", a0 + 20, 16));
	sff_wp_build(wp0, wp1, 2);
	CHECK(wp0[0] == 0x00 && wp0[20] == 0x00);
	CHECK(wp1[0] == 0xff && wp1[110] == 0x87);

	sff_wp_build(wp0, wp1, 0);
	CHECK(wp0[20] == 0xff && wp0[40] == 0xff);
	CHECK(wp1[110] == 0x87);

	memset(hex, '0', sizeof hex);
	hex[sizeof hex - 1] = '\0';
	/* Offset 20: 'CUSTOMNAME....' 16 bytes in the hex image. */
	{
		const char *name = "CUSTOMNAME      ";
		for (i = 0; i < 16; i++) {
			static const char *d = "0123456789abcdef";

			hex[(20 + i) * 2] = d[((unsigned char)name[i]) >> 4];
			hex[(20 + i) * 2 + 1] = d[name[i] & 0xf];
		}
	}
	sfp_cfg_init(&cfg);
	cfg.host_quirk = 1;
	CHECK(sfp_cfg_set(&cfg, "data_eeprom_0", hex) == 0);
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("HUAWEI", a0 + 20, 16));
	CHECK(k_match("MA5671A", a0 + 40, 16));
	CHECK(a0[6] == 0x02);

	sfp_cfg_init(&cfg);
	CHECK(sfp_cfg_set(&cfg, "data_eeprom_0", "zz") == 1);
	CHECK(cfg.data_hex_set[0] == 0);
}

static void poke16(uint8_t *p, uint16_t v)
{
	memcpy(p, &v, sizeof v);
}

static void poke32(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, sizeof v);
}

static void test_ddm(void)
{
	struct sff_ddm_in in;
	struct sff_ddm_out out;
	uint8_t a2[SFF_EE_SIZE];
	uint8_t before95;
	uint8_t before110;
	uint16_t alarm;
	uint16_t warn;
	uint16_t meas[5];

	memset(&in, 0, sizeof in);
	in.temp_rc = -1;
	in.vcc_rc = -1;
	in.tx_rc = -1;
	in.bert_rc = -1;
	in.rx_rc = -1;
	in.ploam_rc = -1;
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[0] == 0 && out.meas[1] == 0 && out.meas[3] == 0);
	CHECK(out.clear_data_ready_bar == 0);

	memset(&in, 0, sizeof in);
	in.temp_raw = 298;
	in.vcc_rc = SFF_VCC_IOCTL_FALLBACK;
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[0] == 6361);
	CHECK(out.meas[1] == 33000);
	CHECK(out.clear_data_ready_bar == 1);

	CHECK(sff_temp_from_raw(273) == 65498);
	CHECK(sff_temp_from_raw(250) == 59610);
	/* int16 -1 is 0xFFFF kelvin. The vivo A2[0x60] word 0xEDDA is this
	 * conversion, not a temperature the optic driver measured. */
	CHECK(sff_temp_from_raw(-1) == 60890);
	CHECK(sff_temp_from_raw(-1) == 0xEDDAu);

	memset(&in, 0, sizeof in);
	poke16(in.vcc_buf + 2, 16384);
	poke16(in.tx_buf + 4, 256);
	poke16(in.tx_buf + 6, 512);
	poke16(in.tx_buf + 0x0c, 256);
	poke16(in.tx_buf + 0x0e, 64);
	poke32(in.tx_buf, 1);
	poke32(in.bert_buf, 0);
	in.ploam_rc = 0;
	in.ploam_state = 5;
	poke32(in.rx_buf + 4, 131072);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[1] == 10000);
	CHECK(out.meas[2] == 500);
	CHECK(out.meas[3] == 10);
	CHECK(out.meas[4] == 10000);
	CHECK(sff_bias_from_raw(2560) == 5000);
	CHECK(sff_rx_from_raw(13107) == 999);

	in.ploam_state = 2;
	in.bert_rc = 0;
	poke32(in.bert_buf, 0);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[3] == 0);
	poke32(in.bert_buf, 1);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[3] == 10);
	poke32(in.tx_buf, 0);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[3] == 0);

	sff_default_a2(a2);
	before95 = a2[95];
	before110 = a2[110];
	meas[0] = 0x5501;
	meas[1] = 0x8000;
	meas[2] = 0x1000;
	meas[3] = 0x2000;
	meas[4] = 0x0100;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK(alarm == 0x8000);
	CHECK((warn & 0x8000) != 0);
	meas[0] = 0x5500;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK((alarm & 0x8000) == 0);
	meas[0] = 0xD7FF;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK((alarm & 0x4000) != 0);
	meas[0] = 0xD800;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK((alarm & 0x4000) == 0);
	meas[0] = 0x1000;
	meas[1] = 0x8DCD;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK(alarm == 0x2000);
	meas[1] = 0x7403;
	sff_alarm_flags(a2, meas, &alarm, &warn);
	CHECK(alarm == 0x1000);

	sff_store_ddm(a2, meas, 0x2000, 0);
	CHECK(a2[95] == before95);
	CHECK(a2[110] == before110);
	CHECK(sff_load_u16be(a2 + 96) == meas[0]);
	CHECK(sff_load_u16be(a2 + 112) == 0x2000);
}

/* R3b A3: level reconciliation of A2[110] bit 6. */
static void laser_level_tests(void)
{
	struct sff_tx_state st = { 0, 0 };

	/* Loading the default image (bit 6 = 0) does nothing. */
	CHECK(sff_tx_plan(&st, 0x01) == SFF_TX_NONE);
	/* A pending disable seen only by level (reload, lost wr_seen). */
	CHECK(sff_tx_plan(&st, 0x41) == SFF_TX_DISABLE);
	/* The disable failed: retried on every pass, never an enable. */
	sff_tx_done(&st, SFF_TX_DISABLE, -1);
	CHECK(st.applied_dis == 0);
	CHECK(sff_tx_plan(&st, 0x41) == SFF_TX_DISABLE);
	CHECK(sff_tx_plan(&st, 0x00) == SFF_TX_NONE);	/* no enable w/o disable */
	CHECK(sff_tx_plan(&st, 0x00) == SFF_TX_NONE);
	/* The disable succeeds. */
	CHECK(sff_tx_plan(&st, 0x41) == SFF_TX_DISABLE);
	sff_tx_done(&st, SFF_TX_DISABLE, 0);
	CHECK(st.applied_dis == 1);
	CHECK(sff_tx_plan(&st, 0x41) == SFF_TX_NONE);
	/* Enable only after the confirmed disable, once per period. */
	CHECK(sff_tx_plan(&st, 0x01) == SFF_TX_ENABLE);
	sff_tx_done(&st, SFF_TX_ENABLE, -1);	/* failed: not retried */
	CHECK(st.applied_dis == 1);
	CHECK(sff_tx_plan(&st, 0x01) == SFF_TX_NONE);
	CHECK(sff_tx_plan(&st, 0x00) == SFF_TX_NONE);
	/* A new disable request re-arms; applied is still 1 so nothing to do. */
	CHECK(sff_tx_plan(&st, 0x40) == SFF_TX_NONE);
	CHECK(sff_tx_plan(&st, 0x00) == SFF_TX_ENABLE);
	sff_tx_done(&st, SFF_TX_ENABLE, 0);
	CHECK(st.applied_dis == 0);
	CHECK(sff_tx_plan(&st, 0x00) == SFF_TX_NONE);
	CHECK(sff_tx_plan(&st, 0x40) == SFF_TX_DISABLE);
}

static void test_laser_and_events(void)
{
	uint8_t cache = 0;
	struct sff_page_plan st;
	struct sff_optic_bits b;
	uint8_t page = 0x01;
	uint32_t dg[2];
	uint8_t ev[64];
	uint8_t tod[40];
	uint8_t a2[SFF_EE_SIZE];
	uint32_t sec = 0x11223344;
	uint32_t week = 0x00002190;

	CHECK(sff_tx_host_write(&cache, 0x00) == SFF_TX_NONE);
	CHECK(sff_tx_host_write(&cache, 0x01) == SFF_TX_NONE);
	CHECK(sff_tx_host_write(&cache, 0x40) == SFF_TX_DISABLE);
	CHECK(cache == 0x40);
	CHECK(sff_tx_host_write(&cache, 0x41) == SFF_TX_NONE);
	CHECK(sff_tx_host_write(&cache, 0x01) == SFF_TX_ENABLE);
	CHECK(sff_tx_host_write(&cache, 0x00) == SFF_TX_NONE);

	laser_level_tests();

	memset(dg, 0, sizeof dg);
	dg[0] = 1;
	dg[1] = 0x3;
	sff_dg_merge(&page, dg);
	CHECK((page & 0x20) != 0);
	CHECK(((page & 0x18) >> 3) == 3);
	dg[0] = 0;
	dg[1] = 1;
	sff_dg_merge(&page, dg);
	CHECK((page & 0x20) == 0);
	CHECK(((page & 0x18) >> 3) == 1);

	sff_page255_plan(0x00, 0x20, &st);
	CHECK(st.need_dg_set == 1);
	CHECK(st.dg_word0 == 1 && st.dg_word1 == 0);
	CHECK(st.gpe_word1 == 0);
	CHECK(st.onu15 == 0);
	sff_page255_plan(0x20, 0x24, &st);
	CHECK(st.need_dg_set == 0);
	CHECK(st.gpe_word1 == 2);
	CHECK(st.dg_word1 == 0);
	sff_page255_plan(0x24, 0x25, &st);
	CHECK(st.need_dg_set == 0);
	CHECK(st.gpe_word1 == 0);
	CHECK(st.onu15 == 1);

	b = sff_optic_event(7, 1, 0);
	CHECK(b.apply && b.mask == 0x08 && b.value == 0x08);
	CHECK((b.mask & SFF_SOFT_TX_DISABLE) == 0);
	b = sff_optic_event(7, 0, 9);
	CHECK(b.apply && b.value == 0);
	b = sff_optic_event(8, 3, 0);
	CHECK(b.mask == 0x04 && b.value == 0x04);
	b = sff_optic_event(4, 2, 0);
	CHECK(b.apply && b.mask == 0x02 && b.value == 0x02);
	b = sff_optic_event(4, 1, 0);
	CHECK(b.apply && b.mask == 0x02 && b.value == 0x00);
	b = sff_optic_event(4, 12, 1);
	CHECK(!b.apply);
	b = sff_optic_event(6, 1, 1);
	CHECK(!b.apply);

	memset(ev, 0, sizeof ev);
	poke32(ev + 8, sec);
	poke32(ev + 12, week);
	ev[16] = 0x0a;
	ev[20] = 0x0b;
	memcpy(ev + 24, "NMEA", 4);
	CHECK(sff_tod_pack(ev, sizeof ev, tod) == 0);
	CHECK(tod[0] == 0x11 && tod[1] == 0x22 && tod[2] == 0x33 && tod[3] == 0x44);
	CHECK(tod[4] == 0x21 && tod[5] == 0x90);
	CHECK(tod[6] == 0x0a && tod[7] == 0x0b);
	CHECK(memcmp(tod + 8, "NMEA", 4) == 0);
	CHECK(tod[12] == 0x27 && tod[39] == 0x27);
	CHECK(sff_tod_pack(ev, 10, tod) == -1);

	sff_default_a2(a2);
	sff_preserve_runtime(a2, 0x41, 0x3c);
	CHECK((a2[110] & SFF_SOFT_TX_DISABLE) != 0);
	CHECK((a2[110] & SFF_DATA_READY_BAR) != 0);
	CHECK(a2[255] == 0x3c);
	cache = 0;
	CHECK(sff_tx_host_write(&cache, a2[110]) == SFF_TX_DISABLE);
}

static void test_uci_files(void)
{
	struct sfp_cfg cfg;
	uint8_t a0[SFF_EE_SIZE];
	uint8_t a2[SFF_EE_SIZE];

	sfp_cfg_init(&cfg);
	CHECK(sfp_cfg_parse_file(&cfg, "fixtures/quirk_on.uci") == 0);
	CHECK(cfg.host_quirk == 1);
	CHECK(cfg.sync_option == 1);
	CHECK(cfg.sgmii_set == 1 && cfg.sgmii_mode == 5);
	CHECK(cfg.vendor_rev_set == 1);
	CHECK(strcmp(cfg.vendor_name, "NOT_THIS") != 0);
	CHECK(cfg.oui_set == 1 && cfg.oui == 0x001A2B);
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("HUAWEI", a0 + 20, 16));
	CHECK(k_match("MA5671A", a0 + 40, 16));
	CHECK(memcmp(a0 + 56, "1.0", 3) == 0);
	CHECK(a0[59] == 0x20);
	CHECK(memcmp(a0 + 68, "ABCD1234", 8) == 0);
	CHECK(a0[76] == 0x20);
	CHECK(memcmp(a0 + 84, "260101", 6) == 0);
	CHECK(a0[90] == 0x20 && a0[83] == 0x20);
	CHECK(a0[37] == 0x00 && a0[38] == 0x1a && a0[39] == 0x2b);
	CHECK(a0[12] == 25);
	CHECK(a0[6] == 0x02);
	CHECK(a0[63] == sum_of(a0, 63));
	CHECK(a0[95] == sum_of(a0 + 64, 31));
	CHECK(a2[95] == sum_of(a2, 95));
	CHECK(cfg.addr[0] == 0x50 && cfg.addr[1] == 0x51);

	sfp_cfg_init(&cfg);
	CHECK(sfp_cfg_parse_file(&cfg, "fixtures/quirk_off.uci") == 0);
	CHECK(cfg.host_quirk == 0);
	CHECK(cfg.sync_option == 0);
	CHECK(cfg.addr[0] == 0x80);
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("ALCL", a0 + 20, 16));
	CHECK(a0[12] == 10);

	sfp_cfg_init(&cfg);
	CHECK(sfp_cfg_parse_file(&cfg, "fixtures/invalid.uci") == 0);
	CHECK(cfg.ignored == 4);
	CHECK(cfg.vendor_rev_set == 0);
	CHECK(cfg.oui_set == 0);
	CHECK(cfg.sgmii_set == 0);
	CHECK(cfg.date_set == 0);
	CHECK(cfg.serial_set == 1);
	CHECK(cfg.vendor_partno_set == 1);
	sfp_cfg_build(&cfg, a0, a2);
	CHECK(k_match("HUAWEI", a0 + 20, 16));
	CHECK(k_match("MA5671A", a0 + 40, 16));
	CHECK(memcmp(a0 + 68, "SN1", 3) == 0);
	CHECK(a0[12] == 10);

	sfp_cfg_init(&cfg);
	cfg.sync_option = 1;
	CHECK(sfp_cfg_parse_sys(&cfg, "fixtures/sys_override.uci") == 0);
	CHECK(cfg.sync_option == 2);
	CHECK(cfg.host_quirk == 0);
	CHECK(sfp_cfg_parse_file(&cfg, "fixtures/missing.uci") == -1);
}

/* Same 12-byte exchange the optic and ONU drivers copy_from_user. */
struct sfp_xchg_layout {
	int32_t error;
	uint32_t length;
	uint32_t p_data;
};

_Static_assert(offsetof(struct sfp_xchg_layout, error) == 0, "xchg.error");
_Static_assert(offsetof(struct sfp_xchg_layout, length) == 4, "xchg.length");
_Static_assert(offsetof(struct sfp_xchg_layout, p_data) == 8, "xchg.p_data");
_Static_assert(sizeof(struct sfp_xchg_layout) == 12, "xchg");

static void test_xchg_and_live_ddm(void)
{
	struct sff_ddm_in in;
	struct sff_ddm_out out;
	uint8_t packed[24];
	uint8_t buf[4];
	uint16_t u16;
	uint32_t u32;
	int rc;

	CHECK(sfp_xchg_result(0, -4006) == -4006);
	CHECK(sfp_xchg_result(0, 0) == 0);
	CHECK(sfp_xchg_result(-22, 0) == -22);
	CHECK(sfp_xchg_result(0, 1) == 0);
	CHECK(sfp_xchg_result(-1, -4006) == -4006);

	CHECK(sff_vcc_status(-EINVAL) == SFF_VCC_IOCTL_FALLBACK);
	CHECK(sff_vcc_status(-ENOTTY) == SFF_VCC_IOCTL_FALLBACK);
	CHECK(sff_vcc_status(-4006) == -4006);
	CHECK(sff_vcc_status(0) == 0);
	CHECK(sff_vcc_status(-EIO) == -EIO);

	/* A READ zeroes the caller buffer before the syscall. A WRITE does not.
	 * fd -1 fails in the kernel, so the exchange error stays 0. */
	buf[0] = 1;
	buf[1] = 2;
	buf[2] = 3;
	buf[3] = 4;
	rc = sfp_dev_ioctl(-1, SFP_IOC_LASER_TEMP, buf, sizeof buf);
	CHECK(rc == -EBADF);
	CHECK(buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0);
	buf[0] = 1;
	rc = sfp_dev_ioctl(-1, SFP_IOC_OPTIC_SET, buf, sizeof buf);
	CHECK(rc == -EBADF);
	CHECK(buf[0] == 1);
	rc = sfp_dev_ioctl(-1, SFP_IOC_TX_DISABLE, NULL, 0);
	CHECK(rc == -EBADF);

	/* goi_init=0: laser word 0xFFFF and OPTIC_STATUS_INTTEMP_UNDERRUN.
	 * That must not become the A2 sample. */
	memset(&in, 0, sizeof in);
	in.temp_rc = -4006;
	in.temp_raw = -1;
	in.vcc_rc = SFF_VCC_IOCTL_FALLBACK;
	CHECK(sff_ddm_live(&in) == 0);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[0] == 0);
	CHECK(out.clear_data_ready_bar == 0);

	memset(&in, 0, sizeof in);
	in.temp_rc = 0;
	in.temp_raw = -1;
	in.vcc_rc = SFF_VCC_IOCTL_FALLBACK;
	CHECK((uint16_t)in.temp_raw == 0xffffu);
	CHECK(sff_temp_from_raw(in.temp_raw) == 0xEDDAu);
	CHECK(sff_ddm_live(&in) == 0);

	/* 4.5.0 TX/RX/BERT are packed and bool is a char. A u32 load at
	 * offset 0 is not the enable flag. */
	memset(packed, 0, sizeof packed);
	packed[0] = 1;
	u16 = 256;
	memcpy(packed + 1, &u16, 2);
	u16 = 512;
	memcpy(packed + 3, &u16, 2);
	u16 = 256;
	memcpy(packed + 5, &u16, 2);
	u16 = 64;
	memcpy(packed + 7, &u16, 2);
	memcpy(&u32, packed, 4);
	CHECK(u32 != 1u);

	memset(&in, 0, sizeof in);
	in.temp_rc = 0;
	in.temp_raw = 298;
	in.vcc_rc = SFF_VCC_IOCTL_FALLBACK;
	in.tx_rc = 0;
	memcpy(in.tx_buf, packed, sizeof in.tx_buf);
	in.bert_rc = 0;
	in.bert_buf[0] = 1;
	in.bert_buf[1] = 0x11;
	in.rx_rc = 0;
	in.rx_buf[0] = 1;
	u16 = 16384;
	memcpy(in.rx_buf + 1, &u16, 2);
	in.ploam_rc = -1;
	CHECK(sff_ddm_live(&in) == 1);
	sff_adapt_driver_status(&in);
	memcpy(&u32, in.tx_buf, 4);
	CHECK(u32 == 1u);
	memcpy(&u16, in.tx_buf + 4, 2);
	CHECK(u16 == 256);
	memcpy(&u16, in.tx_buf + 6, 2);
	CHECK(u16 == 512);
	memcpy(&u16, in.tx_buf + 0x0c, 2);
	CHECK(u16 == 256);
	memcpy(&u16, in.tx_buf + 0x0e, 2);
	CHECK(u16 == 64);
	memcpy(&u32, in.bert_buf, 4);
	CHECK(u32 == 1u);
	memcpy(&u32, in.rx_buf + 4, 4);
	CHECK(u32 == 131072u);
	sff_ddm_convert(&in, &out);
	CHECK(out.meas[0] == 6361);
	CHECK(out.meas[1] == 33000);
	CHECK(out.meas[2] == 500);
	CHECK(out.meas[3] == 10);
	CHECK(out.meas[4] == 10000);
	CHECK(out.clear_data_ready_bar == 1);

	memset(&in, 0, sizeof in);
	memset(in.tx_buf, 0x5a, sizeof in.tx_buf);
	memset(in.bert_buf, 0x5a, sizeof in.bert_buf);
	memset(in.rx_buf, 0x5a, sizeof in.rx_buf);
	in.tx_rc = -1;
	in.bert_rc = -5;
	in.rx_rc = -4006;
	sff_adapt_driver_status(&in);
	CHECK(in.tx_buf[0] == 0x5a && in.tx_buf[23] == 0x5a);
	CHECK(in.bert_buf[0] == 0x5a && in.rx_buf[31] == 0x5a);

	memset(&in, 0, sizeof in);
	in.temp_rc = 0;
	in.temp_raw = 298;
	in.vcc_rc = 0;
	in.ploam_rc = -1;
	CHECK(sff_ddm_live(&in) == 1);
	in.tx_rc = -1;
	CHECK(sff_ddm_live(&in) == 0);
	in.tx_rc = 0;
	in.bert_rc = -1;
	CHECK(sff_ddm_live(&in) == 0);
	in.bert_rc = 0;
	in.rx_rc = -1;
	CHECK(sff_ddm_live(&in) == 0);
	in.rx_rc = 0;
	in.vcc_rc = -EIO;
	CHECK(sff_ddm_live(&in) == 0);
}

/* What onu_io_copy does: copy_to_user(p_data, buf, table->size_out)
 * after the handler, including when the handler did not run. */
struct page_ioc_seen {
	int rd, wr, dg_get, dg_set, onu15;
	uint32_t gpe_len, dg_len;
	uint32_t word1, dg0, dg1, onu15_val;
	int rd_error;
};

static struct page_ioc_seen page_seen;

static void copy_out(void *dst, size_t n)
{
	memset(dst, 0xA5, n);
}

static int fake_page_ioc(int fd, unsigned long cmd, void *arg, uint32_t len)
{
	(void)fd;
	if (cmd == SFP_IOC_DG_GET) {
		page_seen.dg_len = len;
		copy_out(arg, sizeof(struct gtc_dgasp_msg));
		page_seen.dg_get++;
		return 0;
	}
	if (cmd == SFP_IOC_DG_SET) {
		memcpy(&page_seen.dg0, arg, 4);
		memcpy(&page_seen.dg1, (uint8_t *)arg + 4, 4);
		page_seen.dg_set++;
		return 0;
	}
	if (cmd == SFP_IOC_GPE_RD) {
		page_seen.gpe_len = len;
		copy_out(arg, sizeof(struct gpe_capability));
		page_seen.rd++;
		return page_seen.rd_error;
	}
	if (cmd == SFP_IOC_GPE_WR) {
		memcpy(&page_seen.word1, (uint8_t *)arg + 4, 4);
		copy_out(arg, sizeof(struct gpe_eport_create));
		page_seen.wr++;
		return 0;
	}
	if (cmd == SFP_IOC_ONU15) {
		memcpy(&page_seen.onu15_val, arg, 4);
		page_seen.onu15++;
		return 0;
	}
	return -1;
}

static void test_page_copy_out(void)
{
	struct sff_page_plan st;
	int rc;

	memset(&page_seen, 0, sizeof page_seen);
	memset(&st, 0, sizeof st);
	st.need_dg_set = 1;
	st.dg_word0 = 1;
	st.dg_word1 = 3;
	st.gpe_word1 = 2;
	st.onu15 = 1;
	rc = sfp_a2_page_apply(3, &st, fake_page_ioc);
	CHECK(rc == 0);
	CHECK(page_seen.dg_get == 1 && page_seen.dg_set == 1);
	CHECK(page_seen.dg_len == sizeof(struct gtc_dgasp_msg));
	CHECK(page_seen.dg0 == 1 && page_seen.dg1 == 3);
	CHECK(page_seen.rd == 1 && page_seen.wr == 1);
	CHECK(page_seen.gpe_len == sizeof(struct gpe_capability));
	CHECK(page_seen.gpe_len >= sizeof(struct gpe_eport_create));
	CHECK(page_seen.word1 == 2);
	CHECK(page_seen.onu15 == 1 && page_seen.onu15_val == 1);

	/* GPE not initialized: exchange.error is -4, but the copy already
	 * happened. The page update must stop and must not write port-index. */
	memset(&page_seen, 0, sizeof page_seen);
	page_seen.rd_error = -4;
	st.need_dg_set = 0;
	rc = sfp_a2_page_apply(3, &st, fake_page_ioc);
	CHECK(rc == -1);
	CHECK(page_seen.rd == 1);
	CHECK(page_seen.wr == 0);
	CHECK(page_seen.onu15 == 0);
}

int main(void)
{
	test_ioc_numbers();
	test_checksum();
	test_default_image();
	test_profiles_and_identity();
	test_ddm();
	test_xchg_and_live_ddm();
	test_laser_and_events();
	test_uci_files();
	test_page_copy_out();
	if (g_fail) {
		fprintf(stderr, "%d check(s) failed\n", g_fail);
		return 1;
	}
	printf("ok\n");
	return 0;
}
