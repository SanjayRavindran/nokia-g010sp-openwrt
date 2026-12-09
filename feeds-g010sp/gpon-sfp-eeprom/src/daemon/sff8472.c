/* SPDX-License-Identifier: GPL-2.0-only */
#include "sff8472.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>

/* Packed status blocks of gpon-optic-drv 4.5.0. bool is `typedef char bool`
 * there. The factory daemon reads a 4-byte enable and u16s at +4/+6/+0xc/+0xe
 * (TX) and a u32 at +4 (RX); those offsets are not this struct. */
typedef char sff_drv_bool;

struct sff_drv_tx {
	sff_drv_bool tx_enable;
	uint16_t bias_current;
	uint16_t modulation_current;
	uint16_t laser_threshold;
	uint16_t slope_efficiency;
} __attribute__((packed));

struct sff_drv_rx {
	sff_drv_bool rx_enable;
	uint16_t meas_power_1490_rssi;		/* mW << 14 */
	uint16_t meas_voltage_1490_rssi;
	uint16_t meas_current_1490_rssi;
	sff_drv_bool meas_current_1490_rssi_is_positive;
	uint16_t meas_voltage_1550_rf;
	uint16_t meas_voltage_1550_rssi;
	sff_drv_bool loss_of_signal;
	sff_drv_bool loss_of_lock;
} __attribute__((packed));

struct sff_drv_bert {
	sff_drv_bool bert_enable;
	uint32_t word_cnt;
	uint32_t error_cnt;
} __attribute__((packed));

_Static_assert(sizeof(struct sff_drv_tx) == 9, "tx status 4.5.0");
_Static_assert(offsetof(struct sff_drv_tx, bias_current) == 1, "bias");
_Static_assert(offsetof(struct sff_drv_tx, slope_efficiency) == 7, "slope");
_Static_assert(sizeof(struct sff_drv_rx) == 14, "rx status 4.5.0");
_Static_assert(offsetof(struct sff_drv_rx, meas_power_1490_rssi) == 1, "rx pwr");
_Static_assert(sizeof(struct sff_drv_bert) == 9, "bert status 4.5.0");
_Static_assert(sizeof(struct sff_drv_tx) <= 24, "tx buf");
_Static_assert(sizeof(struct sff_drv_rx) <= 32, "rx buf");
_Static_assert(sizeof(struct sff_drv_bert) <= 12, "bert buf");

void sff_pack_u16be(uint8_t *dst, uint16_t v)
{
	dst[0] = (uint8_t)(v >> 8);
	dst[1] = (uint8_t)v;
}

uint16_t sff_load_u16be(const uint8_t *src)
{
	return (uint16_t)(((uint16_t)src[0] << 8) | src[1]);
}

static uint16_t load_u16(const uint8_t *p)
{
	uint16_t v;

	memcpy(&v, p, sizeof v);
	return v;
}

static uint32_t load_u32(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, sizeof v);
	return v;
}

void sff_checksum(uint8_t img[SFF_EE_SIZE], int is_a0)
{
	uint8_t sum = 0;
	int i;

	/* G5 §8.2. A0 resets the sum at byte 63 (CC_BASE = bytes 0..62,
	 * CC_EXT = bytes 64..94). A2 does not, so byte 95 covers 0..94.
	 * The checksum bytes themselves are not added. */
	for (i = 0; i < 96; i++) {
		if (is_a0 && i == 0x3f) {
			img[63] = sum;
			sum = 0;
			continue;
		}
		if (i == 0x5f) {
			img[95] = sum;
			continue;
		}
		sum = (uint8_t)(sum + img[i]);
	}
}

void sff_default_a0(uint8_t img[SFF_EE_SIZE])
{
	memset(img, 0, SFF_EE_SIZE);
	img[0] = 0x03;
	img[1] = 0x04;
	img[2] = 0x01;
	img[11] = 0x03;
	img[12] = 0x19;
	img[14] = 0x28;
	img[15] = 0xff;
	img[65] = 0x1a;
	/* DDM + internally calibrated + average power. Bit 2 (address change
	 * required) must stay 0 or sfp.c drops A2 (R3b A1). */
	img[92] = 0x68;
	/* No soft TX_DISABLE (bit 6): a host read of A2[110] aborted on the
	 * bus (-EAGAIN on the Turris) left bit 6 set in the VPE1 image and the
	 * laser went off in O5. The host keeps the TX_DISABLE pin. */
	img[93] = 0xb0;
	img[94] = 0x05;
}

void sff_default_a2(uint8_t img[SFF_EE_SIZE])
{
	static const uint8_t thr[40] = {
		0x55, 0x00, 0xd8, 0x00, 0x4b, 0x00, 0xec, 0x00,
		0x8d, 0xcc, 0x74, 0x04, 0x87, 0x5a, 0x7a, 0x76,
		0x75, 0x30, 0x00, 0x00, 0x61, 0xa8, 0x00, 0x00,
		0x4e, 0x20, 0x13, 0x88, 0x4e, 0x20, 0x13, 0x88,
		0x07, 0xcb, 0x00, 0x0a, 0x03, 0xe8, 0x00, 0x14,
	};

	memset(img, 0, SFF_EE_SIZE);
	memcpy(img, thr, sizeof thr);
	/* Data_Ready_Bar = 1, soft TX_DISABLE = 0. Not a TX enable. */
	img[SFF_A2_STATUS] = 0x01;
}

int sff_put_string(uint8_t img[SFF_EE_SIZE], unsigned off, unsigned len,
		   const char *s)
{
	size_t n;
	size_t i;

	if (!s || off > SFF_EE_SIZE || len > SFF_EE_SIZE - off)
		return -1;
	n = strlen(s);
	if (n > len)
		return -1;
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];

		if (c < 0x20 || c > 0x7e)
			return -1;
	}
	memset(img + off, 0x20, len);
	if (n)
		memcpy(img + off, s, n);
	return 0;
}

int sff_put_oui(uint8_t img[SFF_EE_SIZE], uint32_t oui24)
{
	if (oui24 > 0xffffffu)
		return -1;
	/* Width-4 masked write at index 36, mask 0x00FFFFFF: byte 36 stays,
	 * bytes 37..39 take the three OUI bytes (SFF-8472). */
	img[37] = (uint8_t)((oui24 >> 16) & 0xff);
	img[38] = (uint8_t)((oui24 >> 8) & 0xff);
	img[39] = (uint8_t)(oui24 & 0xff);
	return 0;
}

int sff_field_empty(const uint8_t *p, unsigned len)
{
	unsigned i;
	int blank = 1;

	for (i = 0; i < len; i++) {
		if (p[i] != 0x00 && p[i] != 0x20)
			blank = 0;
	}
	return blank;
}

void sff_apply_bitrate(uint8_t a0[SFF_EE_SIZE], int sgmii_mode, int mode_set)
{
	int mode = mode_set ? sgmii_mode : -1;

	/* falcon_sgmii_mode 2 or 5 → 2.5 Gbit/s. Anything else, including
	 * "not set", → 1.0 Gbit/s. Units are 100 Mbit/s (G5 §8.4). */
	if (mode == 2 || mode == 5)
		a0[12] = 25;
	else
		a0[12] = 10;
}

void sff_apply_turris(uint8_t a0[SFF_EE_SIZE])
{
	a0[6] = 0x02;
}

void sff_wp_build(uint8_t a0_wp[SFF_EE_SIZE], uint8_t a2_wp[SFF_EE_SIZE],
		  int profile)
{
	memset(a0_wp, 0, SFF_EE_SIZE);
	memset(a2_wp, 0, SFF_EE_SIZE);

	if (profile != 2) {
		memset(a0_wp, 0xff, 128);
		if (profile == 1) {
			memset(a0_wp + 20, 0, 16);
			memset(a0_wp + 40, 0, 16);
			memset(a0_wp + 56, 0, 4);
			memset(a0_wp + 68, 0, 16);
			memset(a0_wp + 84, 0, 8);
			memset(a0_wp + 96, 0, 32);
		}
	}
	memset(a2_wp, 0xff, 128);
	a2_wp[SFF_A2_STATUS] = SFF_WP_STATUS;
}

static int hex_nibble(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int sff_hex_overlay(uint8_t img[SFF_EE_SIZE], const char *hex,
		    const struct sff_range *ranges, int nranges)
{
	uint8_t raw[SFF_EE_SIZE];
	size_t n;
	size_t i;
	int r;

	if (!hex)
		return -1;
	n = strlen(hex);
	if (n == 0 || (n & 1) || n / 2 > SFF_EE_SIZE)
		return -1;
	n /= 2;
	for (i = 0; i < n; i++) {
		int hi = hex_nibble((unsigned char)hex[2 * i]);
		int lo = hex_nibble((unsigned char)hex[2 * i + 1]);

		if (hi < 0 || lo < 0)
			return -1;
		raw[i] = (uint8_t)((hi << 4) | lo);
	}
	for (r = 0; r < nranges; r++) {
		unsigned off = ranges[r].off;
		unsigned end = off + ranges[r].len;
		unsigned j;

		if (off >= SFF_EE_SIZE)
			continue;
		if (end > SFF_EE_SIZE)
			end = SFF_EE_SIZE;
		for (j = off; j < end && j < n; j++)
			img[j] = raw[j];
	}
	return 0;
}

uint32_t sfp_fixunsdfsi(double a)
{
	/* GCC libgcc __fixunsdfsi for a 32-bit result. Negatives wrap through
	 * a signed trunc, they are not saturated to 0 and not stored as a
	 * signed SFF value on purpose (G5 §8.5). */
	if (a != a)
		return 0;
	if (!(a < 2147483648.0)) {
		double shifted = a - 2147483648.0;

		if (!(shifted < 2147483648.0))
			return 0xffffffffu;
		return (uint32_t)(int32_t)shifted + 0x80000000u;
	}
	if (a <= -2147483648.0)
		return (uint32_t)(int32_t)(-2147483647 - 1);
	return (uint32_t)(int32_t)a;
}

static uint16_t narrow_uns(double v)
{
	return (uint16_t)sfp_fixunsdfsi(v);
}

uint16_t sff_temp_from_raw(int16_t kelvin)
{
	double c = (double)kelvin - 273.15;

	return narrow_uns(c * 256.0);
}

uint16_t sff_vcc_from_raw(uint16_t raw)
{
	return narrow_uns((double)raw * 10000.0 / 16384.0);
}

uint16_t sff_bias_from_raw(uint16_t raw)
{
	return narrow_uns((double)raw * 500.0 / 256.0);
}

uint16_t sff_rx_from_raw(uint32_t raw)
{
	return narrow_uns((double)raw * 10000.0 / 131072.0);
}

static uint16_t tx_power_value(const uint8_t tx[24])
{
	double ibias = (double)load_u16(tx + 4) * (1.0 / 256.0);
	double imod = (double)load_u16(tx + 6) * (1.0 / 256.0);
	double ith = (double)load_u16(tx + 0x0c) * (1.0 / 256.0);
	double slope = (double)load_u16(tx + 0x0e) * (1.0 / 64.0);
	double p = slope * (ibias + 0.5 * imod - ith) * 10.0;

	return narrow_uns(p);
}

void sff_ddm_convert(const struct sff_ddm_in *in, struct sff_ddm_out *out)
{
	uint32_t tx_en = 0;
	uint32_t bert_en = 0;
	int tx_live;

	memset(out, 0, sizeof *out);
	if (in->temp_rc == 0) {
		out->meas[0] = sff_temp_from_raw(in->temp_raw);
		out->clear_data_ready_bar = 1;
	}
	if (in->vcc_rc == SFF_VCC_IOCTL_FALLBACK)
		out->meas[1] = SFF_VCC_FALLBACK_SFF;
	else if (in->vcc_rc == 0)
		out->meas[1] = sff_vcc_from_raw(load_u16(in->vcc_buf + 2));

	if (in->tx_rc == 0) {
		tx_en = load_u32(in->tx_buf);
		if (tx_en == 1)
			out->meas[2] = sff_bias_from_raw(load_u16(in->tx_buf + 4));
	}
	if (in->bert_rc == 0)
		bert_en = load_u32(in->bert_buf);

	/* Report only. tx_enable already 1, and BERT or PLOAM O3/O4/O5.
	 * Otherwise the value written is 0. This does not enable the laser. */
	tx_live = in->tx_rc == 0 && tx_en == 1 &&
		  (bert_en == 1 ||
		   (in->ploam_rc == 0 &&
		    (in->ploam_state == 3 || in->ploam_state == 4 ||
		     in->ploam_state == 5)));
	if (tx_live)
		out->meas[3] = tx_power_value(in->tx_buf);

	if (in->rx_rc == 0)
		out->meas[4] = sff_rx_from_raw(load_u32(in->rx_buf + 4));
}

int sff_vcc_status(int rc)
{
	/* MM nr 10 is not in 4.5.0 (OPTIC_MM_MAX is 9). The driver returns
	 * -EINVAL before any exchange error. Factory compared against -4802
	 * and substituted 3.300 V; any other Vcc error still aborts the sample. */
	if (rc == -EINVAL || rc == -ENOTTY)
		return SFF_VCC_IOCTL_FALLBACK;
	return rc;
}

static void store_u16(uint8_t *p, uint16_t v)
{
	memcpy(p, &v, sizeof v);
}

static void store_u32(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, sizeof v);
}

void sff_adapt_driver_status(struct sff_ddm_in *in)
{
	if (in->tx_rc == 0) {
		struct sff_drv_tx tx;
		uint8_t raw[24];

		memcpy(raw, in->tx_buf, sizeof raw);
		memcpy(&tx, raw, sizeof tx);
		memset(in->tx_buf, 0, sizeof in->tx_buf);
		store_u32(in->tx_buf, tx.tx_enable ? 1u : 0u);
		store_u16(in->tx_buf + 4, tx.bias_current);
		store_u16(in->tx_buf + 6, tx.modulation_current);
		store_u16(in->tx_buf + 0x0c, tx.laser_threshold);
		store_u16(in->tx_buf + 0x0e, tx.slope_efficiency);
	}
	if (in->bert_rc == 0) {
		struct sff_drv_bert bert;

		memcpy(&bert, in->bert_buf, sizeof bert);
		memset(in->bert_buf, 0, sizeof in->bert_buf);
		store_u32(in->bert_buf, bert.bert_enable ? 1u : 0u);
	}
	if (in->rx_rc == 0) {
		struct sff_drv_rx rx;
		uint32_t code;

		memcpy(&rx, in->rx_buf, sizeof rx);
		/* Driver power is mW<<14. The factory scale is *10000/2^17,
		 * so the same milliwatts are a code three bits larger. */
		code = (uint32_t)rx.meas_power_1490_rssi << 3;
		memset(in->rx_buf, 0, sizeof in->rx_buf);
		store_u32(in->rx_buf + 4, code);
	}
}

int sff_ddm_live(const struct sff_ddm_in *in)
{
	/* Factory writes the ten DDM bytes only when the whole conversion
	 * returns 0. Temperature is first: 0xFFFF plus OPTIC_STATUS_INTTEMP_*
	 * means the external sensor was never measured (goi_init still 0,
	 * temperature_ext still 0, below tabletemp_extcorr_min). Publishing
	 * int16 -1 yields 0xEDDA, about -18 C. */
	if (in->temp_rc != 0)
		return 0;
	if ((uint16_t)in->temp_raw == 0xffffu)
		return 0;
	if (in->vcc_rc != 0 && in->vcc_rc != SFF_VCC_IOCTL_FALLBACK)
		return 0;
	if (in->tx_rc != 0 || in->bert_rc != 0 || in->rx_rc != 0)
		return 0;
	return 1;
}

void sff_alarm_flags(const uint8_t a2[40], const uint16_t meas[5],
		     uint16_t *alarm, uint16_t *warn)
{
	int ch;

	*alarm = 0;
	*warn = 0;
	for (ch = 0; ch < 5; ch++) {
		const uint8_t *t = a2 + (unsigned)ch * 8;
		uint16_t ha = sff_load_u16be(t + 0);
		uint16_t la = sff_load_u16be(t + 2);
		uint16_t hw = sff_load_u16be(t + 4);
		uint16_t lw = sff_load_u16be(t + 6);
		uint16_t m = meas[ch];
		int high;
		int low;
		int wh;
		int wl;
		uint16_t bit_h = (uint16_t)(0x8000u >> (ch * 2));
		uint16_t bit_l = (uint16_t)(0x4000u >> (ch * 2));

		if (ch == 0) {
			int16_t sm = (int16_t)m;

			high = sm > (int16_t)ha;
			low = sm < (int16_t)la;
			wh = sm > (int16_t)hw;
			wl = sm < (int16_t)lw;
		} else {
			high = m > ha;
			low = m < la;
			wh = m > hw;
			wl = m < lw;
		}
		if (high)
			*alarm |= bit_h;
		if (low)
			*alarm |= bit_l;
		if (wh)
			*warn |= bit_h;
		if (wl)
			*warn |= bit_l;
	}
}

void sff_store_ddm(uint8_t a2[SFF_EE_SIZE], const uint16_t meas[5],
		   uint16_t alarm, uint16_t warn)
{
	int i;

	for (i = 0; i < 5; i++)
		sff_pack_u16be(a2 + SFF_A2_DDM + i * 2, meas[i]);
	sff_pack_u16be(a2 + SFF_A2_ALARM, alarm);
	sff_pack_u16be(a2 + SFF_A2_WARN, warn);
}

enum sff_tx_act sff_tx_host_write(uint8_t *cache, uint8_t new_byte)
{
	uint8_t prev = (uint8_t)(*cache & SFF_SOFT_TX_DISABLE);
	uint8_t next = (uint8_t)(new_byte & SFF_SOFT_TX_DISABLE);
	enum sff_tx_act act = SFF_TX_NONE;

	if (prev != next)
		act = next ? SFF_TX_DISABLE : SFF_TX_ENABLE;
	*cache = new_byte;
	return act;
}

enum sff_tx_act sff_tx_plan(struct sff_tx_state *st, uint8_t a2_110)
{
	if (a2_110 & SFF_SOFT_TX_DISABLE) {
		st->enable_latch = 0;
		return st->applied_dis ? SFF_TX_NONE : SFF_TX_DISABLE;
	}
	if (st->applied_dis && !st->enable_latch) {
		st->enable_latch = 1;
		return SFF_TX_ENABLE;
	}
	return SFF_TX_NONE;
}

void sff_tx_done(struct sff_tx_state *st, enum sff_tx_act act, int rc)
{
	if (rc != 0)
		return;
	if (act == SFF_TX_DISABLE)
		st->applied_dis = 1;
	else if (act == SFF_TX_ENABLE)
		st->applied_dis = 0;
}

void sff_dg_merge(uint8_t *page, const uint32_t dg_words[2])
{
	if (dg_words[0] != 0)
		*page = (uint8_t)(*page | 0x20);
	else
		*page = (uint8_t)(*page & (uint8_t)~0x20);
	*page = (uint8_t)((*page & (uint8_t)~0x18) |
			  ((dg_words[1] & 0xffu) << 3));
}

void sff_page255_plan(uint8_t cache, uint8_t new_byte, struct sff_page_plan *st)
{
	memset(st, 0, sizeof *st);
	st->need_dg_set = ((cache ^ new_byte) & SFF_DG_MASK) != 0;
	st->dg_word0 = (new_byte & 0x20) ? 1u : 0u;
	st->dg_word1 = (uint32_t)((new_byte & 0x18) >> 3);
	st->gpe_word1 = ((new_byte & 5) == 4) ? 2u : 0u;
	st->onu15 = (uint32_t)(new_byte & 3);
}

struct sff_optic_bits sff_optic_event(uint32_t id, uint32_t data0,
				      uint32_t data1)
{
	struct sff_optic_bits b;

	(void)data1;
	memset(&b, 0, sizeof b);
	if (id == 7) {
		b.apply = 1;
		b.mask = 0x08;
		b.value = data0 != 0 ? 0x08 : 0;
	} else if (id == 8) {
		b.apply = 1;
		b.mask = 0x04;
		b.value = data0 != 0 ? 0x04 : 0;
	} else if (id == 4 && data0 == 2) {
		/* OPTIC_IRQ_LOS (2): assert A2[110] bit 1 RX_LOS. */
		b.apply = 1;
		b.mask = 0x02;
		b.value = 0x02;
	} else if (id == 4 && data0 == 1) {
		/* OPTIC_IRQ_SD (1): clear A2[110] bit 1 RX_LOS. */
		b.apply = 1;
		b.mask = 0x02;
		b.value = 0x00;
	}
	return b;
}

int sff_tod_pack(const uint8_t *event, unsigned event_len, uint8_t out[40])
{
	uint32_t sec;
	uint32_t week_word;
	unsigned i;
	unsigned nmea;

	/* Need the 8-byte FIFO header plus sec/week/pps/acc and 32 NMEA. */
	if (event_len < 24u + 32u)
		return -1;
	memcpy(&sec, event + 8, sizeof sec);
	memcpy(&week_word, event + 12, sizeof week_word);
	out[0] = (uint8_t)(sec >> 24);
	out[1] = (uint8_t)(sec >> 16);
	out[2] = (uint8_t)(sec >> 8);
	out[3] = (uint8_t)sec;
	sff_pack_u16be(out + 4, (uint16_t)week_word);
	out[6] = event[16];
	out[7] = event[20];
	nmea = 0;
	for (i = 0; i < 32; i++) {
		uint8_t c = event[24 + i];

		if (c == 0)
			break;
		out[8 + i] = c;
		nmea = i + 1;
	}
	for (i = nmea; i < 32; i++)
		out[8 + i] = 0x27;
	return 0;
}

void sff_preserve_runtime(uint8_t a2[SFF_EE_SIZE], uint8_t cur110,
			  uint8_t cur255)
{
	a2[SFF_A2_STATUS] = (uint8_t)((a2[SFF_A2_STATUS] &
				       (uint8_t)~SFF_SOFT_TX_DISABLE) |
				      (cur110 & SFF_SOFT_TX_DISABLE));
	a2[SFF_A2_PAGE] = cur255;
}
