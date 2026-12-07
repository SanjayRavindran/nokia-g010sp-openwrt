/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SFP_CFG_H
#define SFP_CFG_H

#include "sff8472.h"

#define SFP_CFG_STR		33
#define SFP_CFG_HEX		513

struct sfp_cfg {
	int host_quirk;		/* default 0 (empty vendor/PN). 1: HUAWEI / MA5671A, makes the
			 * host kernel add 2500BASE-X: needs a 2.5G SerDes (R3b A5) */
	int sync_option;	/* eeprom / eeprom_sync_option, default 1 */
	int sgmii_mode;
	int sgmii_set;
	unsigned addr[2];
	char vendor_name[SFP_CFG_STR];
	char vendor_partno[SFP_CFG_STR];
	char vendor_rev[SFP_CFG_STR];
	char serial_no[SFP_CFG_STR];
	char datecode[SFP_CFG_STR];
	int vendor_name_set;
	int vendor_partno_set;
	int vendor_rev_set;
	int serial_set;
	int date_set;
	int oui_set;
	uint32_t oui;
	char data_hex[2][SFP_CFG_HEX];
	int data_hex_set[2];
	int ignored;
};

void sfp_cfg_init(struct sfp_cfg *c);

/* 0 applied or deliberately empty, 1 field ignored (invalid). */
int sfp_cfg_set(struct sfp_cfg *c, const char *key, const char *val);

/* Section name "default". -1 if the file cannot be opened. */
int sfp_cfg_parse_file(struct sfp_cfg *c, const char *path);

/* sys.features.eeprom_sync_option, if that file and section exist. */
int sfp_cfg_parse_sys(struct sfp_cfg *c, const char *path);

/* Missing file → defaults (still a valid image). */
int sfp_cfg_load(struct sfp_cfg *c, const char *confdir);

int sfp_cfg_build(const struct sfp_cfg *c, uint8_t a0[SFF_EE_SIZE],
		  uint8_t a2[SFF_EE_SIZE]);

int sfp_cfg_store_images(const char *confdir, const uint8_t a0[SFF_EE_SIZE],
			 const uint8_t a2[SFF_EE_SIZE]);

#endif
