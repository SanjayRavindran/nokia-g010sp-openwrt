/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Bit-banged I2C slave. Master clocks. Sequential read wraps at 256.
 * Slave writes apply the WP mask; a local ioctl does not go through here.
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#include "i2c_engine.h"

#include <stddef.h>

_Static_assert(sizeof(struct sfp_eeprom_inst) == SFP_EEPROM_INST_STRIDE,
	       "instance stride");
_Static_assert(offsetof(struct sfp_eeprom_inst, data) == 0x001, "data");
_Static_assert(offsetof(struct sfp_eeprom_inst, wp) == 0x101, "wp");
_Static_assert(offsetof(struct sfp_eeprom_inst, wr_seen) == 0x201, "wr");
_Static_assert(offsetof(struct sfp_eeprom_inst, rd_seen) == 0x221, "rd");
_Static_assert(offsetof(struct sfp_eeprom_inst, tag) == 0x241, "tag");
_Static_assert(offsetof(struct sfp_eeprom_inst, addr) == 0x242, "addr");
_Static_assert(sizeof(struct sfp_eeprom_shared) == SFP_EEPROM_SHARED_SIZE,
	       "mailbox size");
_Static_assert(offsetof(struct sfp_eeprom_shared, scl_to_units) ==
		       SFP_EEPROM_OFF_TOUNITS,
	       "scl timeout");
_Static_assert(offsetof(struct sfp_eeprom_shared, sda_gpio) ==
		       SFP_EEPROM_OFF_SDA,
	       "sda");
_Static_assert(offsetof(struct sfp_eeprom_shared, scl_gpio) ==
		       SFP_EEPROM_OFF_SCL,
	       "scl");
_Static_assert(offsetof(struct sfp_eeprom_shared, processing_enable) ==
		       SFP_EEPROM_OFF_PROC,
	       "flag");
_Static_assert(sizeof(struct sfp_eeprom_ioc_hdr) == SFP_EEPROM_HDR_SIZE,
	       "ioctl header");

void sfp_engine_data_init(struct sfp_eeprom_shared *mem)
{
	unsigned int i;

	mem->inst[0].tag = 0;
	mem->inst[0].addr = SFP_EEPROM_ADDR_A0;
	mem->inst[1].tag = 1;
	mem->inst[1].addr = SFP_EEPROM_ADDR_A2;
	for (i = 0; i < 256; i++) {
		mem->inst[0].data[i] = (uint8_t)(i ^ 0x80u);
		mem->inst[1].data[i] = (uint8_t)(i ^ 0x7fu);
	}
}

static int wait_scl(struct sfp_engine *eng, int level)
{
	uint32_t start = eng->ops->ticks(eng->ctx);

	for (;;) {
		if (eng->ops->read_scl(eng->ctx) == level)
			return 0;
		if ((uint32_t)(eng->ops->ticks(eng->ctx) - start) >=
		    eng->scl_timeout)
			return 1;
	}
}

/*
 * MSB first. While SCL stays high, SDA is sampled again.
 * SDA rising  → STOP (-3). SDA falling → repeated START (-2).
 */
static int read_byte(struct sfp_engine *eng)
{
	int acc = 0;
	int bit;

	for (bit = 0; bit < 8; bit++) {
		int sample;
		int now;

		if (wait_scl(eng, 1))
			return SFP_I2C_TIMEOUT;
		sample = eng->ops->read_sda(eng->ctx) ? 1 : 0;
		acc = (acc << 1) | sample;
		for (;;) {
			if (!eng->ops->read_scl(eng->ctx))
				break;
			now = eng->ops->read_sda(eng->ctx) ? 1 : 0;
			if (now != sample) {
				if (now)
					return SFP_I2C_STOP;
				return SFP_I2C_RESTART;
			}
		}
	}
	return acc;
}

/* ACK: SDA driven low for one SCL pulse, then released. */
static int send_ack(struct sfp_engine *eng)
{
	eng->ops->drive_sda(eng->ctx, 1);
	if (wait_scl(eng, 1))
		return -1;
	if (wait_scl(eng, 0))
		return -1;
	eng->ops->drive_sda(eng->ctx, 0);
	return 0;
}

static struct sfp_eeprom_inst *match_inst(struct sfp_eeprom_shared *mem,
					  unsigned int addr7)
{
	/* 7-bit compare. An address >= 0x80 never matches. Inst 0 first. */
	if (addr7 == mem->inst[0].addr)
		return &mem->inst[0];
	if (addr7 == mem->inst[1].addr)
		return &mem->inst[1];
	return NULL;
}

static void write_next(struct sfp_eeprom_inst *inst, uint8_t value)
{
	uint8_t off = inst->offset;
	uint8_t old = inst->data[off];

	inst->data[off] = sfp_eeprom_merge(old, value, inst->wp[off]);
	sfp_eeprom_seen_set(inst->wr_seen, off);
	inst->offset = (uint8_t)(off + 1u);
}

static uint8_t read_next(struct sfp_eeprom_inst *inst)
{
	uint8_t off = inst->offset;
	uint8_t value = inst->data[off];

	sfp_eeprom_seen_set(inst->rd_seen, off);
	inst->offset = (uint8_t)(off + 1u);
	return value;
}

/*
 * Shift one byte out, MSB first. Index runs 7, 6, ... 0 and the loop
 * exits with the index at -1. Bit value 0 drives SDA, bit value 1
 * releases it. Then SDA is released and the master's ACK is sampled
 * (0 = another byte). SCL is waited low after that sample so the next
 * bit is set up while the clock is low.
 * Returns 0 if the master ACKed, 1 on NACK, -1 on timeout.
 */
static int write_byte(struct sfp_engine *eng, uint8_t data)
{
	int bit;
	int ack;

	for (bit = 7; bit >= 0; bit--) {
		eng->ops->drive_sda(eng->ctx, ((data >> bit) & 1) ? 0 : 1);
		if (wait_scl(eng, 1))
			return -1;
		if (wait_scl(eng, 0))
			return -1;
	}
	eng->ops->drive_sda(eng->ctx, 0);
	if (wait_scl(eng, 1))
		return -1;
	ack = eng->ops->read_sda(eng->ctx) ? 1 : 0;
	if (wait_scl(eng, 0))
		return -1;
	return ack ? 1 : 0;
}

static void release_both(struct sfp_engine *eng)
{
	eng->ops->drive_sda(eng->ctx, 0);
	eng->ops->drive_scl(eng->ctx, 0);
}

int sfp_engine_transaction(struct sfp_engine *eng)
{
	struct sfp_eeprom_inst *inst;
	int byte;
	int first;
	uint32_t units = eng->mem->scl_to_units;

	if (!units)
		units = SFP_SCL_UNITS_DEFAULT;
	eng->scl_timeout = units << SFP_SCL_UNIT_SHIFT;

	if (wait_scl(eng, 0))
		goto out;

again:
	byte = read_byte(eng);
	if (byte < 0)
		goto out;
	inst = match_inst(eng->mem, (unsigned int)byte >> 1);
	if (!inst)
		goto out;
	if (send_ack(eng))
		goto out;

	if ((byte & 1) == 0) {
		first = 1;
		for (;;) {
			byte = read_byte(eng);
			if (byte == SFP_I2C_RESTART) {
				if (wait_scl(eng, 0))
					goto out;
				goto again;
			}
			if (byte < 0)
				goto out;
			if (first) {
				inst->offset = (uint8_t)byte;
				first = 0;
			} else {
				write_next(inst, (uint8_t)byte);
			}
			if (send_ack(eng))
				goto out;
		}
	}

	for (;;) {
		int more;

		more = write_byte(eng, read_next(inst));
		if (more != 0)
			goto out;
	}

out:
	release_both(eng);
	return 0;
}

int sfp_engine_on_start(struct sfp_engine *eng)
{
	if (!eng->mem->processing_enable)
		return 0;
	return sfp_engine_transaction(eng);
}
