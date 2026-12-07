/* SPDX-License-Identifier: GPL-2.0-only */
/* SFF-8472 image, checksum, DDM scale and the A2[110]/A2[255] decisions.
 * Pure: no device nodes. Formulas are G5 §8.2–§8.5, not the GPL shift macros
 * where those disagree with the daemon. */
#ifndef SFF8472_H
#define SFF8472_H

#include <stdint.h>

#define SFF_EE_SIZE		256
#define SFF_A2_DDM		96
#define SFF_A2_STATUS		110
#define SFF_A2_ALARM		112
#define SFF_A2_WARN		116
#define SFF_A2_TOD		120
#define SFF_A2_PAGE		255

#define SFF_SOFT_TX_DISABLE	0x40
/* A0[93] enhanced options: soft TX_DISABLE implemented */
#define SFF_A0_ENH_OPTIONS	93
#define SFF_ENH_SOFT_TX_DISABLE	0x40
#define SFF_DATA_READY_BAR	0x01
#define SFF_WP_STATUS		0x87
#define SFF_DG_MASK		0x38

#define SFF_VCC_IOCTL_FALLBACK	(-4802)
#define SFF_VCC_FALLBACK_SFF	33000

enum sff_tx_act {
	SFF_TX_NONE = 0,
	SFF_TX_ENABLE = 1,	/* bit 6 went 1 → 0 */
	SFF_TX_DISABLE = 2	/* bit 6 went 0 → 1 */
};

struct sff_range {
	uint16_t off;
	uint16_t len;
};

struct sff_ddm_in {
	int temp_rc;
	int16_t temp_raw;	/* device word cast to int16, as the daemon does */
	int vcc_rc;
	uint8_t vcc_buf[4];
	int tx_rc;
	uint8_t tx_buf[24];
	int bert_rc;
	uint8_t bert_buf[12];
	int rx_rc;
	uint8_t rx_buf[32];
	int ploam_rc;
	uint32_t ploam_state;
};

struct sff_ddm_out {
	uint16_t meas[5];		/* temp, vcc, bias, tx power, rx power */
	int clear_data_ready_bar;	/* 1 only when the laser-temp read worked */
};

struct sff_optic_bits {
	int apply;
	uint8_t mask;
	uint8_t value;
};

struct sff_page_plan {
	int need_dg_set;	/* bits 5:3 changed against the cache */
	uint32_t dg_word0;
	uint32_t dg_word1;
	uint32_t gpe_word1;
	uint32_t onu15;
};

void sff_checksum(uint8_t img[SFF_EE_SIZE], int is_a0);
void sff_default_a0(uint8_t img[SFF_EE_SIZE]);
void sff_default_a2(uint8_t img[SFF_EE_SIZE]);

int sff_put_string(uint8_t img[SFF_EE_SIZE], unsigned off, unsigned len,
		   const char *s);
int sff_put_oui(uint8_t img[SFF_EE_SIZE], uint32_t oui24);
int sff_field_empty(const uint8_t *p, unsigned len);

void sff_apply_bitrate(uint8_t a0[SFF_EE_SIZE], int sgmii_mode, int mode_set);
void sff_apply_turris(uint8_t a0[SFF_EE_SIZE]);

/* profile: 1 restricted, 2 unrestricted, anything else closed (G5 §8.4). */
void sff_wp_build(uint8_t a0_wp[SFF_EE_SIZE], uint8_t a2_wp[SFF_EE_SIZE],
		  int profile);

int sff_hex_overlay(uint8_t img[SFF_EE_SIZE], const char *hex,
		    const struct sff_range *ranges, int nranges);

uint32_t sfp_fixunsdfsi(double a);
uint16_t sff_temp_from_raw(int16_t kelvin);
uint16_t sff_vcc_from_raw(uint16_t raw);
uint16_t sff_bias_from_raw(uint16_t raw);
uint16_t sff_rx_from_raw(uint32_t raw);

void sff_ddm_convert(const struct sff_ddm_in *in, struct sff_ddm_out *out);

/* 4.5.0 has no MM nr 10. Its ioctl returns -EINVAL; the factory driver
 * returned -4802 and the daemon then stores 3.300 V. Map only that miss. */
int sff_vcc_status(int rc);

/* Rewrite a successful 4.5.0 packed status (bool is a char) into the
 * word layout the converter reads. Failed reads are left alone. */
void sff_adapt_driver_status(struct sff_ddm_in *in);

/* 1 when factory would write A2[96..]. A failed read, or laser
 * temperature 0xFFFF, leaves the bytes already in the EEPROM. */
int sff_ddm_live(const struct sff_ddm_in *in);
void sff_alarm_flags(const uint8_t a2[40], const uint16_t meas[5],
		     uint16_t *alarm, uint16_t *warn);
void sff_store_ddm(uint8_t a2[SFF_EE_SIZE], const uint16_t meas[5],
		   uint16_t alarm, uint16_t warn);

/* Host write of A2[110]. Updates *cache to new_byte. Never treats a load
 * of the default image as a transition: caller must not invoke this on ioctl
 * image writes. */
enum sff_tx_act sff_tx_host_write(uint8_t *cache, uint8_t new_byte);

/*
 * Level reconciliation of the host's soft TX_DISABLE (A2[110] bit 6) with
 * what was applied to the laser. applied_dis is set only after a DISABLE
 * ioctl succeeded. ENABLE is planned only when applied_dis is set (so only
 * after a confirmed disable) and at most once per period with bit 6 = 0
 * (enable_latch): a failed enable is not retried. A failed DISABLE is
 * retried on every pass. On doubt the laser stays off.
 */
struct sff_tx_state {
	int applied_dis;
	int enable_latch;
};
enum sff_tx_act sff_tx_plan(struct sff_tx_state *st, uint8_t a2_110);
void sff_tx_done(struct sff_tx_state *st, enum sff_tx_act act, int rc);

void sff_dg_merge(uint8_t *page, const uint32_t dg_words[2]);
void sff_page255_plan(uint8_t cache, uint8_t new_byte, struct sff_page_plan *st);
struct sff_optic_bits sff_optic_event(uint32_t id, uint32_t data0,
				      uint32_t data1);

/* 40 bytes at A2[120]: sec, week, pps, acc, NMEA. Returns 0 or -1. */
int sff_tod_pack(const uint8_t *event, unsigned event_len,
		 uint8_t out[40]);

/* Reload must not issue a TX ioctl. Keep the host's soft-TX bit and the
 * dying-gasp page byte already in the device. */
void sff_preserve_runtime(uint8_t a2[SFF_EE_SIZE], uint8_t cur110,
			  uint8_t cur255);

void sff_pack_u16be(uint8_t *dst, uint16_t v);
uint16_t sff_load_u16be(const uint8_t *src);

#endif
