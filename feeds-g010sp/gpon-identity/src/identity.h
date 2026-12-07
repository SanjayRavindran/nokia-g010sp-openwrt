/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GPON_IDENTITY_H
#define GPON_IDENTITY_H

#include <stdio.h>
#include <stddef.h>

enum id_field {
	ID_SERIAL = 0,
	ID_PLOAM_PASSWORD,
	ID_REGISTRATION_ID,
	ID_VENDOR_ID,
	ID_HW_VERSION,
	ID_EQUIPMENT_ID,
	ID_OMCC_VERSION,
	ID_SW_VERSION0,
	ID_SW_VERSION1,
	ID_SW_ACTIVE,
	ID_SW_COMMITTED,
	ID_SW_VALID0,
	ID_SW_VALID1,
	ID_MAC_HOST,
	ID_MAC_LCT,
	ID_FIELD_COUNT
};

enum id_source {
	ID_SRC_NONE = 0,
	ID_SRC_FACTORY = 1,
	ID_SRC_UCI = 2
};

/* 72 hex digits (registration id) + NUL, with headroom. */
#define ID_NORM_MAX 80
/* Longest accepted raw token: 36× "0xHH" plus spaces. */
#define ID_RAW_MAX 200

struct id_value {
	char text[ID_NORM_MAX];
	unsigned char present;
	unsigned char source;
};

struct gpon_id {
	struct id_value v[ID_FIELD_COUNT];
	unsigned char ignored[ID_FIELD_COUNT];
};

typedef void (*id_log_fn)(int pri, const char *msg);

void id_set_log_hook(id_log_fn fn);
void id_log(int pri, const char *fmt, ...);

const char *id_field_name(enum id_field field);

/* 0 and a normalized value in out, or -1. Does not log. */
int id_normalize(enum id_field field, const char *raw, char *out, size_t out_sz);

void id_reset(struct gpon_id *id);

/*
 * env_text is fw_printenv output (key=value lines). mtd_text is /proc/mtd.
 * cmdline is /proc/cmdline. Any pointer may be NULL.
 * Does not copy unknown keys. Invalid known keys are dropped and logged
 * without the value.
 */
void id_load_factory_text(struct gpon_id *id, const char *env_text,
			  const char *mtd_text, const char *cmdline);

/* Same as id_load_factory_text, but env is read line by line. */
int id_load_factory_stream(struct gpon_id *id, FILE *fp,
			   const char *mtd_text, const char *cmdline);

/* uci_show is `uci show gpon.identity` output. Empty option = no override. */
void id_derive_vendor(struct gpon_id *id);
void id_apply_uci_text(struct gpon_id *id, const char *uci_show);
int id_apply_uci_stream(struct gpon_id *id, FILE *fp);
void id_apply_uci(struct gpon_id *id, enum id_field field, const char *raw);

/* NUL-terminated. 0 on success, -1 if buf is too small. */
int id_render_file(const struct gpon_id *id, char *buf, size_t buf_sz);
int id_render_json(const struct gpon_id *id, char *buf, size_t buf_sz);

/* host= / lct0= lines for UCI overrides only. Factory MACs are omitted. */
int id_render_mac_lines(const struct gpon_id *id, char *buf, size_t buf_sz);

/*
 * 1 if serial, ploam_password or registration_id changed and old_text is
 * a previous file body. msg never contains the secret values.
 */
int id_ranging_notice(const char *old_text, const char *new_text,
		      char *msg, size_t msg_sz);

/* Atomic replace, mode 0600. Creates parent directories 0755. */
int id_write_file(const char *path, const char *body);

#endif
