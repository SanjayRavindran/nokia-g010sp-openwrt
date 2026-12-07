/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * VPE1 SFP EEPROM slave. Open-drain bit-bang on gpio1 (KSEG1 0xbe800100).
 * Pin numbers come from the mailbox (the kernel publishes 39 and 40);
 * the bit is pin % 32, so 39 → bit 7 (SDA) and 40 → bit 8 (SCL).
 * Does not touch the laser.
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#include "i2c_engine.h"

/* gpio1, KSEG1 of physical 0x1e800100. Offsets match gpio-falcon.c. */
#define GPIO1_BASE		0xbe800100u
#define GPIO_IN			0x04u
#define GPIO_EXINTCR0		0x18u
#define GPIO_IRNCR		0x20u
#define GPIO_IRNENSET		0x30u
#define GPIO_OUTCLR		0x44u
#define GPIO_DIRSET		0x48u
#define GPIO_DIRCLR		0x4cu

/*
 * Unnamed blocks from G5 §5. The kernel does not write these.
 * 0xbf880330 gets 0x20 once. 0xbd004204 is spun on until it reads 0,
 * then written 0 again. Do not invent a producer for that word.
 */
#define SFP_ONCE_STORE		0xbf880330u
#define SFP_GATE		0xbd004204u

struct gpio_ctx {
	uint32_t sda_bit;
	uint32_t scl_bit;
};

static void mmio_write(uint32_t addr, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)addr = val;
	asm volatile("ssnop" ::: "memory");
}

static uint32_t mmio_read(uint32_t addr)
{
	uint32_t val;

	val = *(volatile uint32_t *)(uintptr_t)addr;
	asm volatile("ssnop" ::: "memory");
	return val;
}

static int gpio_level(uint32_t bit)
{
	return (mmio_read(GPIO1_BASE + GPIO_IN) & bit) ? 1 : 0;
}

static void gpio_drive(uint32_t bit, int low)
{
	if (low) {
		mmio_write(GPIO1_BASE + GPIO_OUTCLR, bit);
		mmio_write(GPIO1_BASE + GPIO_DIRSET, bit);
	} else {
		mmio_write(GPIO1_BASE + GPIO_DIRCLR, bit);
	}
}

static int read_sda(void *ctx)
{
	return gpio_level(((struct gpio_ctx *)ctx)->sda_bit);
}

static int read_scl(void *ctx)
{
	return gpio_level(((struct gpio_ctx *)ctx)->scl_bit);
}

static void drive_sda(void *ctx, int low)
{
	gpio_drive(((struct gpio_ctx *)ctx)->sda_bit, low);
}

static void drive_scl(void *ctx, int low)
{
	gpio_drive(((struct gpio_ctx *)ctx)->scl_bit, low);
}

static uint32_t count_ticks(void *ctx)
{
	uint32_t c;

	(void)ctx;
	asm volatile("mfc0 %0, $9" : "=r"(c));
	return c;
}

static const struct sfp_pin_ops gpio_ops = {
	.read_sda = read_sda,
	.read_scl = read_scl,
	.drive_sda = drive_sda,
	.drive_scl = drive_scl,
	.ticks = count_ticks,
};

/*
 * G5 §5, on VPE1's TC (mftc0/mttc0), not the kernel's mfc0 sequence.
 * VPEConf0 ($1, sel 2) bit 16 cleared.
 * VPEOpt ($1, sel 7) stored as 0x700, not OR'd.
 * Status ($12) stored as 0x800. Bit 11 only. IE stays 0. Not IM7.
 */
static void vpe1_cp0_setup(void)
{
	unsigned int val;
	unsigned int tc;

	/*
	 * F3b/A4: mftc0/mttc0 act on the TC in this VPE's VPEControl.TargTC,
	 * which nobody sets (reset value 0 = TC0 = Linux on VPE0). Point it at
	 * our own TC (TCBind.CurTC) before the first access.
	 */
	asm volatile(
		".set push\n"
		".set mips32r2\n"
		".set mt\n"
		"mfc0 %0, $2, 2\n"
		".set pop\n"
		: "=r"(tc));
	tc = (tc >> 21) & 0xffu;
	asm volatile(
		".set push\n"
		".set mips32r2\n"
		".set mt\n"
		"mfc0 %0, $1, 1\n"
		".set pop\n"
		: "=r"(val));
	val = (val & ~0xffu) | tc;
	asm volatile(
		".set push\n"
		".set mips32r2\n"
		".set mt\n"
		"mtc0 %0, $1, 1\n"
		"ehb\n"
		".set pop\n"
		:: "r"(val));

	asm volatile(
		".set push\n"
		".set noreorder\n"
		".set mips32r2\n"
		".set mt\n"
		"mftc0 %0, $1, 2\n"
		".set pop\n"
		: "=r"(val));
	val &= ~0x00010000u;
	asm volatile(
		".set push\n"
		".set noreorder\n"
		".set mips32r2\n"
		".set mt\n"
		"mttc0 %0, $1, 2\n"
		"ehb\n"
		".set pop\n"
		:: "r"(val));

	val = 0x700u;
	asm volatile(
		".set push\n"
		".set noreorder\n"
		".set mips32r2\n"
		".set mt\n"
		"mttc0 %0, $1, 7\n"
		"ehb\n"
		".set pop\n"
		:: "r"(val));

	val = 0x800u;
	asm volatile(
		".set push\n"
		".set noreorder\n"
		".set mips32r2\n"
		"mtc0 %0, $12, 0\n"
		"ehb\n"
		".set pop\n"
		:: "r"(val));
}

static void cpu_wait(void)
{
	asm volatile("wait" ::: "memory");
}

static void cpu_sync(void)
{
	asm volatile("sync" ::: "memory");
}

void sfp_vpe_main(void)
{
	struct sfp_eeprom_shared *mem =
		(struct sfp_eeprom_shared *)(uintptr_t)SFP_EEPROM_SHARED_KSEG0;
	struct gpio_ctx pins;
	struct sfp_engine eng;
	volatile uint32_t *gate =
		(volatile uint32_t *)(uintptr_t)SFP_GATE;

	vpe1_cp0_setup();
	mmio_write(SFP_ONCE_STORE, 0x20u);

	sfp_engine_data_init(mem);
	pins.sda_bit = 1u << (mem->sda_gpio & 31u);
	pins.scl_bit = 1u << (mem->scl_gpio & 31u);
	/* Idle is both lines released. SCL first, then SDA. */
	gpio_drive(pins.scl_bit, 0);
	gpio_drive(pins.sda_bit, 0);

	/* Falling / level-low on SDA. EXINTCR1 is left alone (probe wrote 0). */
	mmio_write(GPIO1_BASE + GPIO_EXINTCR0,
		   mmio_read(GPIO1_BASE + GPIO_EXINTCR0) | pins.sda_bit);
	mmio_write(GPIO1_BASE + GPIO_IRNENSET, pins.sda_bit);

	eng.ops = &gpio_ops;
	eng.ctx = &pins;
	eng.mem = mem;

	for (;;) {
		unsigned int again = 0;

		cpu_wait();
		/*
		 * G5 order: check, transaction, sync, clear IRNCR. A START that
		 * arrives after the STOP and before the clear is lost, so look
		 * at the lines again after the clear (F3b/M1) and rerun. The
		 * retries are bounded: a bus stuck low must not spin forever.
		 */
		do {
			if (read_sda(&pins) == 0 && read_scl(&pins) != 0 &&
			    mem->processing_enable) {
				while (*gate)
					;
				sfp_engine_transaction(&eng);
				*gate = 0;
			}
			cpu_sync();
			mmio_write(GPIO1_BASE + GPIO_IRNCR, pins.sda_bit);
		} while (read_sda(&pins) == 0 && read_scl(&pins) != 0 &&
			 mem->processing_enable && ++again < 4u);
	}
}
