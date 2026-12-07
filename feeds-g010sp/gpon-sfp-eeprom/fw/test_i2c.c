/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Host-side master for the VPE I2C engine. Open-drain, scripted.
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#include "i2c_engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum sop {
	SOP_TX = 1,
	SOP_RX_ACK,
	SOP_RX_NACK,
	SOP_RESTART,
	SOP_STOP
};

enum phase {
	PH_START = 0,
	PH_LOW,
	PH_HIGH,
	PH_STOP_HOLD,
	PH_RESTART_HOLD,
	PH_AFTER_COND,
	PH_DONE
};

enum rise_kind {
	RISE_NONE = 0,
	RISE_BIT,
	RISE_ACK,
	RISE_SLAVE_BIT,
	RISE_MACK,
	RISE_STOP,
	RISE_RESTART
};

struct step {
	enum sop op;
	uint8_t byte;
};

struct sim {
	const struct step *steps;
	int nsteps;
	int si;
	int bit;
	int phase;
	int rise_kind;
	int master_sda_rel;
	int master_scl_rel;
	int slave_sda_low;
	int slave_scl_low;
	int stall;
	unsigned int ops;
	int runaway;
	int slave_acks;
	uint8_t rx_acc;
	uint8_t rx_got[8];
	int nrx;
	/* time: CP0 Count stand-in, advances on every pin read */
	uint32_t now;
	uint32_t tick_per_op;
	/* pause: SCL held low this many reads (tick_pause each) before a rise */
	unsigned int pause_reads;
	uint32_t tick_pause;
	int low_armed;
	unsigned int pause_left;
};

static int g_fail;

static void expect(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		g_fail++;
	}
}

static int line_sda(const struct sim *s)
{
	return s->master_sda_rel && !s->slave_sda_low;
}

static int line_scl(const struct sim *s)
{
	return s->master_scl_rel && !s->slave_scl_low;
}

static void sim_advance(struct sim *s)
{
	s->si++;
	s->bit = 7;
	s->rx_acc = 0;
	if (s->si >= s->nsteps)
		s->phase = PH_DONE;
}

static void sim_on_fell(struct sim *s)
{
	const struct step *st;

	if (s->si >= s->nsteps)
		return;
	st = &s->steps[s->si];
	if (st->op == SOP_TX && s->rise_kind == RISE_BIT) {
		s->bit--;
		return;
	}
	if (st->op == SOP_TX && s->rise_kind == RISE_ACK) {
		sim_advance(s);
		return;
	}
	if ((st->op == SOP_RX_ACK || st->op == SOP_RX_NACK) &&
	    s->rise_kind == RISE_SLAVE_BIT) {
		s->bit--;
		return;
	}
	if ((st->op == SOP_RX_ACK || st->op == SOP_RX_NACK) &&
	    s->rise_kind == RISE_MACK) {
		if (s->nrx < 8)
			s->rx_got[s->nrx++] = s->rx_acc;
		sim_advance(s);
		return;
	}
	if (st->op == SOP_RESTART && s->rise_kind == RISE_RESTART) {
		sim_advance(s);
		return;
	}
	if (st->op == SOP_STOP && s->rise_kind == RISE_STOP)
		sim_advance(s);
}

static void sim_do_rise(struct sim *s)
{
	const struct step *st;

	if (s->si >= s->nsteps) {
		s->phase = PH_DONE;
		s->runaway++;
		return;
	}
	st = &s->steps[s->si];
	s->master_scl_rel = 1;
	s->phase = PH_HIGH;

	if (st->op == SOP_STOP) {
		s->master_sda_rel = 0;
		s->rise_kind = RISE_STOP;
		return;
	}
	if (st->op == SOP_RESTART) {
		s->master_sda_rel = 1;
		s->rise_kind = RISE_RESTART;
		return;
	}
	if (st->op == SOP_TX) {
		if (s->bit >= 0) {
			s->master_sda_rel = ((st->byte >> s->bit) & 1) ? 1 : 0;
			s->rise_kind = RISE_BIT;
			return;
		}
		s->master_sda_rel = 1;
		s->rise_kind = RISE_ACK;
		if (s->slave_sda_low)
			s->slave_acks++;
		return;
	}
	if (st->op == SOP_RX_ACK || st->op == SOP_RX_NACK) {
		if (s->bit >= 0) {
			s->master_sda_rel = 1;
			s->rise_kind = RISE_SLAVE_BIT;
			s->rx_acc = (uint8_t)((s->rx_acc << 1) |
					      (line_sda(s) ? 1 : 0));
			return;
		}
		s->master_sda_rel = (st->op == SOP_RX_ACK) ? 0 : 1;
		s->rise_kind = RISE_MACK;
		return;
	}
	s->runaway++;
}

static uint32_t sim_ticks(void *ctx)
{
	return ((struct sim *)ctx)->now;
}

static int sim_read_scl(void *ctx)
{
	struct sim *s = ctx;

	s->now += s->tick_per_op;

	if (++s->ops > 200000u) {
		s->runaway++;
		return 0;
	}
	if (s->stall)
		return line_scl(s);

	if (s->phase == PH_START) {
		s->master_scl_rel = 0;
		s->phase = PH_LOW;
		s->bit = 7;
		return 0;
	}
	if (s->phase == PH_LOW) {
		if (!s->low_armed) {
			s->low_armed = 1;
			s->pause_left = s->pause_reads;
		}
		if (s->pause_left) {
			s->pause_left--;
			s->now += s->tick_pause;
			return 0;
		}
		s->low_armed = 0;
		sim_do_rise(s);
		return line_scl(s);
	}
	if (s->phase == PH_HIGH) {
		if (s->rise_kind == RISE_STOP) {
			s->phase = PH_STOP_HOLD;
			return 1;
		}
		if (s->rise_kind == RISE_RESTART) {
			s->phase = PH_RESTART_HOLD;
			return 1;
		}
		s->master_scl_rel = 0;
		s->phase = PH_LOW;
		sim_on_fell(s);
		return 0;
	}
	if (s->phase == PH_STOP_HOLD || s->phase == PH_RESTART_HOLD)
		return 1;
	if (s->phase == PH_AFTER_COND) {
		s->master_scl_rel = 0;
		s->phase = PH_LOW;
		sim_on_fell(s);
		return 0;
	}
	return line_scl(s);
}

static int sim_read_sda(void *ctx)
{
	struct sim *s = ctx;

	s->now += s->tick_per_op;
	if (s->phase == PH_STOP_HOLD) {
		s->master_sda_rel = 1;
		s->phase = PH_AFTER_COND;
		return line_sda(s);
	}
	if (s->phase == PH_RESTART_HOLD) {
		s->master_sda_rel = 0;
		s->phase = PH_AFTER_COND;
		return line_sda(s);
	}
	return line_sda(s);
}

static void sim_drive_sda(void *ctx, int low)
{
	((struct sim *)ctx)->slave_sda_low = low ? 1 : 0;
}

static void sim_drive_scl(void *ctx, int low)
{
	((struct sim *)ctx)->slave_scl_low = low ? 1 : 0;
}

static const struct sfp_pin_ops sim_ops = {
	.read_sda = sim_read_sda,
	.read_scl = sim_read_scl,
	.drive_sda = sim_drive_sda,
	.drive_scl = sim_drive_scl,
	.ticks = sim_ticks,
};

static void sim_init(struct sim *s, const struct step *steps, int n)
{
	memset(s, 0, sizeof(*s));
	s->steps = steps;
	s->nsteps = n;
	s->bit = 7;
	s->tick_per_op = 28;	/* ~55 CPU cycles at Count = CPU/2 */
	s->phase = PH_START;
	/* START already visible: SDA low, SCL high. */
	s->master_sda_rel = 0;
	s->master_scl_rel = 1;
}

static void zero_mem(struct sfp_eeprom_shared *m)
{
	memset(m, 0, sizeof(*m));
	m->inst[0].addr = SFP_EEPROM_ADDR_A0;
	m->inst[1].addr = SFP_EEPROM_ADDR_A2;
	m->processing_enable = 1;
	m->sda_gpio = 39;
	m->scl_gpio = 40;
}

static void run(struct sfp_eeprom_shared *m, struct sim *s)
{
	struct sfp_engine eng;

	eng.ops = &sim_ops;
	eng.ctx = s;
	eng.mem = m;
	sfp_engine_transaction(&eng);
	expect(!s->runaway, "master script overrun");
}

static void test_data_init(void)
{
	struct sfp_eeprom_shared m;
	unsigned int i;

	memset(&m, 0, sizeof(m));
	m.sda_gpio = 39;
	m.scl_gpio = 40;
	m.processing_enable = 0;
	sfp_engine_data_init(&m);
	expect(m.inst[0].tag == 0 && m.inst[0].addr == 0x50, "inst0 id");
	expect(m.inst[1].tag == 1 && m.inst[1].addr == 0x51, "inst1 id");
	expect(m.sda_gpio == 39 && m.scl_gpio == 40, "gpio numbers kept");
	expect(m.processing_enable == 0, "flag not set by data_init");
	for (i = 0; i < 256; i++) {
		if (m.inst[0].data[i] != (uint8_t)(i ^ 0x80u) ||
		    m.inst[1].data[i] != (uint8_t)(i ^ 0x7fu)) {
			expect(0, "xor fill");
			return;
		}
	}
}

static void test_write_and_wp(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 5 },
		{ SOP_TX, 0x00 },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[5] = 0xff;
	m.inst[0].wp[5] = 0x87;
	sim_init(&s, steps, 4);
	run(&m, &s);
	/* (0x00 & ~0x87) | (0xFF & 0x87) = 0x87. Bits 6..3 were writable. */
	expect(m.inst[0].data[5] == 0x87, "wp keeps 7,2,1,0");
	expect(m.inst[0].offset == 6, "offset after one data byte");
	expect(sfp_eeprom_seen_test(m.inst[0].wr_seen, 5), "wr_seen 5");
	expect(!sfp_eeprom_seen_test(m.inst[0].rd_seen, 5), "no rd_seen");
	expect(s.slave_acks == 3, "ack addr, offset, data");
}

static void test_wp_open_bits(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 5 },
		{ SOP_TX, 0xff },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[5] = 0x00;
	m.inst[0].wp[5] = 0x87;
	sim_init(&s, steps, 4);
	run(&m, &s);
	/* (0xFF & ~0x87) | 0 = 0x78. Frozen bits stay 0. */
	expect(m.inst[0].data[5] == 0x78, "wp lets 6,5,4,3 through");
}

static void test_offset_only_stop(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 0x07 },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[7] = 0x3c;
	sim_init(&s, steps, 3);
	run(&m, &s);
	expect(m.inst[0].offset == 0x07, "set_offs");
	expect(m.inst[0].data[7] == 0x3c, "offset write is not a data write");
	expect(!sfp_eeprom_seen_test(m.inst[0].wr_seen, 7), "no wr_seen");
}

static void test_current_read(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA1 },
		{ SOP_RX_NACK, 0 },
	};

	zero_mem(&m);
	m.inst[0].offset = 4;
	m.inst[0].data[4] = 0x42;
	sim_init(&s, steps, 2);
	run(&m, &s);
	expect(s.nrx == 1 && s.rx_got[0] == 0x42, "current-address read");
	expect(m.inst[0].offset == 5, "offset incremented");
	expect(sfp_eeprom_seen_test(m.inst[0].rd_seen, 4), "rd_seen 4");
}

static void test_restart_and_wrap(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 255 },
		{ SOP_RESTART, 0 },
		{ SOP_TX, 0xA1 },
		{ SOP_RX_ACK, 0 },
		{ SOP_RX_NACK, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[255] = 0x11;
	m.inst[0].data[0] = 0x22;
	sim_init(&s, steps, 6);
	run(&m, &s);
	expect(s.nrx == 2, "two bytes read");
	expect(s.rx_got[0] == 0x11 && s.rx_got[1] == 0x22, "wrap 255 → 0");
	expect(m.inst[0].offset == 1, "offset after wrap");
	expect(sfp_eeprom_seen_test(m.inst[0].rd_seen, 255), "rd_seen 255");
	expect(sfp_eeprom_seen_test(m.inst[0].rd_seen, 0), "rd_seen 0");
}

static void test_a2_write(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA2 },
		{ SOP_TX, 3 },
		{ SOP_TX, 0x5a },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[3] = 0x01;
	sim_init(&s, steps, 4);
	run(&m, &s);
	expect(m.inst[1].data[3] == 0x5a, "A2 write");
	expect(m.inst[0].data[3] == 0x01, "A0 untouched");
	expect(sfp_eeprom_seen_test(m.inst[1].wr_seen, 3), "A2 wr_seen");
	expect(!sfp_eeprom_seen_test(m.inst[0].wr_seen, 3), "A0 no wr_seen");
}

static void test_nack_address(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0x22 },
	};

	zero_mem(&m);
	m.inst[0].data[0] = 0xaa;
	sim_init(&s, steps, 1);
	run(&m, &s);
	expect(s.slave_acks == 0, "unknown address is not acked");
	expect(m.inst[0].data[0] == 0xaa, "image unchanged");
	expect(m.inst[0].offset == 0, "offset unchanged");
}

static void test_addr_disabled(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
	};

	zero_mem(&m);
	m.inst[0].addr = 0x80;
	sim_init(&s, steps, 1);
	run(&m, &s);
	expect(s.slave_acks == 0, "addr >= 0x80 disables the instance");
}

static void test_flag_off(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	struct sfp_engine eng;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 1 },
		{ SOP_TX, 0xff },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.processing_enable = 0;
	m.inst[0].data[1] = 0x10;
	sim_init(&s, steps, 4);
	eng.ops = &sim_ops;
	eng.ctx = &s;
	eng.mem = &m;
	sfp_engine_on_start(&eng);
	expect(s.ops == 0, "flag 0 does not touch the bus");
	expect(m.inst[0].data[1] == 0x10, "image unchanged while disabled");
}

static void test_scl_timeout(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
	};
	uint32_t want;

	/* default timeout */
	zero_mem(&m);
	sim_init(&s, steps, 1);
	s.stall = 1;
	run(&m, &s);
	want = SFP_SCL_UNITS_DEFAULT << SFP_SCL_UNIT_SHIFT;
	expect(s.now >= want && s.now < want + 4 * s.tick_per_op + 100,
	       "wait_scl gives up at the default time");
	expect(s.slave_acks == 0, "timeout does not ack");

	/* timeout from the mailbox: 100 units */
	zero_mem(&m);
	m.scl_to_units = 100;
	sim_init(&s, steps, 1);
	s.stall = 1;
	run(&m, &s);
	want = 100u << SFP_SCL_UNIT_SHIFT;
	expect(s.now >= want && s.now < want + 4 * s.tick_per_op + 100,
	       "wait_scl honours scl_to_units");
}

/* Master holds SCL low for a long time every bit (i2c-mv64xxx IRQ latency). */
static void test_long_pauses(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA1 },
		{ SOP_RX_ACK, 0 },
		{ SOP_RX_NACK, 0 },
		{ SOP_STOP, 0 },
	};

	/* 5 ms at 200 MHz = 1M ticks per pause, under the 10.5 ms default */
	zero_mem(&m);
	m.inst[0].data[0] = 0xa5;
	m.inst[0].data[1] = 0x3c;
	sim_init(&s, steps, 4);
	s.pause_reads = 100;
	s.tick_pause = 10000;
	run(&m, &s);
	expect(s.nrx == 2 && s.rx_got[0] == 0xa5 && s.rx_got[1] == 0x3c,
	       "read completes with 5 ms SCL-low pauses");

	/* 3M ticks > default: engine releases the bus, master reads 0xff */
	zero_mem(&m);
	m.inst[0].data[0] = 0xa5;
	sim_init(&s, steps, 4);
	s.pause_reads = 300;
	s.tick_pause = 10000;
	run(&m, &s);
	expect(s.slave_acks == 0, "pause beyond the timeout aborts before ack");
	expect(!s.slave_sda_low && !s.slave_scl_low, "bus released after abort");

	/* mailbox timeout of 4000 units (~20 ms at 200 MHz) rides out 15 ms */
	zero_mem(&m);
	m.scl_to_units = 4000;
	m.inst[0].data[0] = 0xa5;
	m.inst[0].data[1] = 0x3c;
	sim_init(&s, steps, 4);
	s.pause_reads = 300;
	s.tick_pause = 10000;
	run(&m, &s);
	expect(s.nrx == 2 && s.rx_got[0] == 0xa5 && s.rx_got[1] == 0x3c,
	       "scl_to_units widens the tolerance");
}

static void test_frozen_still_seen(void)
{
	struct sfp_eeprom_shared m;
	struct sim s;
	const struct step steps[] = {
		{ SOP_TX, 0xA0 },
		{ SOP_TX, 9 },
		{ SOP_TX, 0x00 },
		{ SOP_STOP, 0 },
	};

	zero_mem(&m);
	m.inst[0].data[9] = 0xa5;
	m.inst[0].wp[9] = 0xff;
	sim_init(&s, steps, 4);
	run(&m, &s);
	expect(m.inst[0].data[9] == 0xa5, "0xFF mask freezes the byte");
	expect(sfp_eeprom_seen_test(m.inst[0].wr_seen, 9),
	       "frozen write still sets wr_seen");
	expect(m.inst[0].offset == 10, "offset advances anyway");
}

int main(void)
{
	test_data_init();
	test_write_and_wp();
	test_wp_open_bits();
	test_offset_only_stop();
	test_current_read();
	test_restart_and_wrap();
	test_a2_write();
	test_nack_address();
	test_addr_disabled();
	test_flag_off();
	test_scl_timeout();
	test_long_pauses();
	test_frozen_still_seen();
	if (g_fail) {
		fprintf(stderr, "%d failure(s)\n", g_fail);
		return 1;
	}
	printf("sfp i2c engine: all tests passed\n");
	return 0;
}
