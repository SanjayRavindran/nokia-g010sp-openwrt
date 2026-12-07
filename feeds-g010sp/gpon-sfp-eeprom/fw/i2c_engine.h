/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * I2C slave engine shared by the VPE1 firmware and the host test.
 * The master owns the clock. This side never delays a bit.
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#ifndef SFP_I2C_ENGINE_H
#define SFP_I2C_ENGINE_H

#include "sfp_eeprom.h"

/*
 * wait_scl gives up after a time, not a poll count: the Marvell TWSI
 * master of the Turris (i2c-mv64xxx) holds SCL low between bytes until
 * its IRQ handler runs, which can take milliseconds under load.
 * mem->scl_to_units is in units of 1024 CP0 Count ticks (the kmod
 * fills it for about 8 ms). 0 selects the default below: 2048 units =
 * 2M ticks = 10.5 ms if Count runs at 200 MHz (CPU 400 MHz / 2, not
 * verified), 21 ms at 100 MHz. Both stay under the SMBus tTIMEOUT.
 */
#define SFP_SCL_UNIT_SHIFT	10
#define SFP_SCL_UNITS_DEFAULT	2048u

/* read_byte results below zero. A non-negative value is the byte. */
#define SFP_I2C_TIMEOUT		(-1)
#define SFP_I2C_RESTART		(-2)
#define SFP_I2C_STOP		(-3)

/*
 * Open-drain pins. drive_*(ctx, 1) drives 0 (OUTCLR+DIRSET).
 * drive_*(ctx, 0) releases (DIRCLR). read_* returns 0 or 1.
 * SCL is released except on the abort path, which releases both.
 */
struct sfp_pin_ops {
	int (*read_sda)(void *ctx);
	int (*read_scl)(void *ctx);
	void (*drive_sda)(void *ctx, int low);
	void (*drive_scl)(void *ctx, int low);
	/* Free-running 32-bit counter (CP0 Count on the VPE). */
	uint32_t (*ticks)(void *ctx);
};

struct sfp_engine {
	const struct sfp_pin_ops *ops;
	void *ctx;
	struct sfp_eeprom_shared *mem;
	uint32_t scl_timeout;	/* ticks, set by the transaction */
};

/* XOR fill and default addresses. Does not touch gpio numbers or the flag. */
void sfp_engine_data_init(struct sfp_eeprom_shared *mem);

/*
 * One transaction. The caller has already seen a START (SDA low, SCL high).
 * Returns 0. Lines are released on the way out.
 */
int sfp_engine_transaction(struct sfp_engine *eng);

/* Same, but a no-op while processing_enable is 0. */
int sfp_engine_on_start(struct sfp_engine *eng);

#endif
