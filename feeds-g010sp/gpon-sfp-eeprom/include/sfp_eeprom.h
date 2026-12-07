/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * SFP EEPROM slave ABI. Clean-room from G5 §3 (shared memory) and §7.2
 * (char devices and ioctls). Frozen for the userspace daemon: do not
 * reorder fields, renumber ioctls, or change struct sizes without a
 * note in gpon-sfp-eeprom/PORT_NOTES.md.
 *
 * This header is the contract between the kernel bridge, the VPE1
 * firmware and the daemon. It does not touch the laser. A2[110] bit 6
 * is the daemon's business.
 *
 * Copyright (c) 2026 the falcon-gpon-feed authors
 */
#ifndef SFP_EEPROM_H
#define SFP_EEPROM_H

#if defined(__KERNEL__)
#include <linux/types.h>
typedef u8 uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef s32 int32_t;
#else
#include <stddef.h>
#include <stdint.h>
#endif

/* Two minors. /dev/sfp_eeprom0 is A0, /dev/sfp_eeprom1 is A2. */
#define SFP_EEPROM_NDEV			2
#define SFP_EEPROM_DEV0			"/dev/sfp_eeprom0"
#define SFP_EEPROM_DEV1			"/dev/sfp_eeprom1"
#define SFP_EEPROM_CLASS_NAME		"sfp_i2c"
#define SFP_EEPROM_CHRDEV_NAME		"sfp_i2c"

/* Factory image name was sfp_i2c_vpe.bin. This is the clean-room blob. */
#define SFP_EEPROM_FW_NAME		"sfp_eeprom_vpe.bin"

/*
 * Shared mailbox. Physical 0x1f200200, KSEG0 0x9f200200, 0x494 bytes.
 * Not inside mpsmbx (physical 0x1f200000, size 0x200). Do not move it
 * and do not map it uncached: both VPEs use this cached address.
 */
#define SFP_EEPROM_SHARED_PHYS		0x1f200200u
#define SFP_EEPROM_SHARED_KSEG0		0x9f200200u
#define SFP_EEPROM_SHARED_SIZE		0x494u
#define SFP_EEPROM_INST_STRIDE		0x243u

/* Tail of the mailbox, absolute from the base. */
#define SFP_EEPROM_OFF_TOUNITS		0x486u
#define SFP_EEPROM_OFF_SDA		0x488u
#define SFP_EEPROM_OFF_SCL		0x48cu
#define SFP_EEPROM_OFF_PROC		0x490u

/* Default 7-bit addresses. A value >= 0x80 matches no address byte. */
#define SFP_EEPROM_ADDR_A0		0x50u
#define SFP_EEPROM_ADDR_A2		0x51u

/* VPE image is linked here (KSEG0). Physical is 0x03f00000. U-Boot passes
 * vpe1_mem=1M (SFP_EEPROM_VPE_MEM): that is the loader window, checked on
 * its own in sfp_start_vpe. It is not the no-map split and it is not how
 * many bytes may be copied.
 *
 * The DT reserves 0x03f00000..0x03f1ffff for VPE1. The next byte is
 * ramoops (patch 0010). SFP_EEPROM_VPE_IMAGE_MAX is that reservation.
 * fw/vpe.ld asserts _stack <= 0x83f20000, which only covers the image
 * this tree builds. A replaced blob is capped here, before the copy.
 */
#define SFP_EEPROM_VPE_LOAD		0x83f00000u
#define SFP_EEPROM_VPE_PHYS		0x03f00000u
#define SFP_EEPROM_VPE_MEM		0x00100000u
#define SFP_EEPROM_VPE_IMAGE_MAX	0x00020000u

/* True when copying `size` bytes at SFP_EEPROM_VPE_LOAD stays inside both
 * the 128 KiB VPE reservation and the loader window (max_mem). The driver
 * must consult this before memcpy: sfp_fixup runs on the copy. */
static inline int sfp_eeprom_vpe_copy_ok(size_t size, uint32_t max_mem)
	__attribute__((unused));
static inline int sfp_eeprom_vpe_copy_ok(size_t size, uint32_t max_mem)
{
	return size <= (size_t)max_mem &&
	       size <= (size_t)SFP_EEPROM_VPE_IMAGE_MAX;
}

/*
 * TCHalt of another TC, sampled from the diagnostic. Not mailbox ABI.
 * H is bit 0 (MIPS MT TCHALT_H). TCRESTART is a stable PC only while H
 * is set. Setting H on a TC that was running must be undone, with every
 * other bit put back, before VPE configuration state is left. A TC that
 * already had H set is not written: writing 0 would resume it.
 */
#define SFP_TC_SAMPLE_H			1u

enum {
	SFP_TC_SAMPLE_LEAVE = 0,
	SFP_TC_SAMPLE_HALT = 1,
};

struct sfp_tc_sample {
	int action;
	uint32_t halt_value;
	uint32_t restore;
};

static inline void sfp_tc_sample_plan(uint32_t tchalt, struct sfp_tc_sample *plan)
	__attribute__((unused));
static inline void sfp_tc_sample_plan(uint32_t tchalt, struct sfp_tc_sample *plan)
{
	plan->halt_value = SFP_TC_SAMPLE_H;
	if (tchalt & SFP_TC_SAMPLE_H) {
		plan->action = SFP_TC_SAMPLE_LEAVE;
		plan->restore = tchalt;
	} else {
		plan->action = SFP_TC_SAMPLE_HALT;
		plan->restore = tchalt & ~SFP_TC_SAMPLE_H;
	}
}

/*
 * One instance. Minor N is base + N * 0x243.
 * +0x000 offset    I2C current address, wraps mod 256
 * +0x001 data[256] image. Char-device read/write and ioctls skip WP.
 * +0x101 wp[256]   slave-write mask. 1 = bit frozen.
 * +0x201 wr_seen   256 bits, byte = off>>3, bit = off&7. Slave sets,
 *                  ioctl 6 reads and clears.
 * +0x221 rd_seen   same packing. Ioctl 7 reads and clears.
 * +0x241 tag       firmware writes 0 / 1. The kernel does not use it.
 * +0x242 addr      7-bit I2C address.
 */
struct sfp_eeprom_inst {
	uint8_t offset;
	uint8_t data[256];
	uint8_t wp[256];
	uint8_t wr_seen[32];
	uint8_t rd_seen[32];
	uint8_t tag;
	uint8_t addr;
};

/*
 * Two instances occupy 0x486 bytes. inst1.tag / inst1.addr are at
 * +0x484 / +0x485 (those are real fields, not padding). The u32 tail
 * is aligned at +0x488. +0x486 was padding; F3b uses it as the u16
 * scl_to_units (offsets and total size unchanged, the old daemon never
 * touched it): SCL wait timeout of the VPE1 engine in units of 1024
 * CP0 Count ticks. 0 = firmware default. The kmod fills it from
 * mips_hpt_frequency (about 8 ms). SDA at +0x488, SCL at +0x48c,
 * processing_enable at +0x490. Total 0x494.
 *
 * processing_enable: the VPE answers the bus only when this is 1.
 * The daemon sets it last, after the image, the addresses and the WP.
 */
struct sfp_eeprom_shared {
	struct sfp_eeprom_inst inst[SFP_EEPROM_NDEV];
	uint16_t scl_to_units;
	uint32_t sda_gpio;
	uint32_t scl_gpio;
	uint32_t processing_enable;
};

/*
 * Slave write-protect, and ioctl 11's masked update. Same formula.
 * mask bit 1 keeps the old data bit. 0x00 is open, 0xFF is frozen,
 * 0x87 freezes bits 7,2,1,0 (A2[110] leaves 6,5,4,3 writable).
 * Char-device read/write and ioctls 0/9 do not use this.
 */
static inline uint8_t sfp_eeprom_merge(uint8_t old, uint8_t value,
				       uint8_t mask)
	__attribute__((unused));
static inline uint8_t sfp_eeprom_merge(uint8_t old, uint8_t value,
				       uint8_t mask)
{
	return (uint8_t)((value & (uint8_t)~mask) | (old & mask));
}

/* Seen-bit packing. Bit 0 of the byte is the lowest offset of the group. */
static inline void sfp_eeprom_seen_set(uint8_t *bits, uint8_t off)
	__attribute__((unused));
static inline void sfp_eeprom_seen_set(uint8_t *bits, uint8_t off)
{
	bits[off >> 3] = (uint8_t)(bits[off >> 3] | (uint8_t)(1u << (off & 7)));
}

static inline int sfp_eeprom_seen_test(const uint8_t *bits, uint8_t off)
	__attribute__((unused));
static inline int sfp_eeprom_seen_test(const uint8_t *bits, uint8_t off)
{
	return (bits[off >> 3] & (uint8_t)(1u << (off & 7))) != 0;
}

static inline void sfp_eeprom_seen_clear(uint8_t *bits, uint8_t off)
	__attribute__((unused));
static inline void sfp_eeprom_seen_clear(uint8_t *bits, uint8_t off)
{
	bits[off >> 3] = (uint8_t)(bits[off >> 3] &
				   (uint8_t)~(1u << (off & 7)));
}

/*
 * Ioctl argument is this 12-byte header, not the data buffer.
 * status: in 0, out 0 or -3 (range). The syscall itself stays 0.
 * length: in, size of the user buffer. Out, size_in of the command
 *         when the table command has the READ bit, otherwise 0.
 * buf:    32-bit userspace pointer. The daemon and the kernel are MIPS32.
 *
 * MIPS ioctl encoding (_IOC_DIRSHIFT 29, 13-bit size at bit 16).
 * Type 'S' (0x53). Direction in the table command, not the user's:
 *   bit 31 WRITE (copy user → bounce, min(length, size_out))
 *   bit 30 READ  (copy size_in bytes bounce → user)
 * A failed access_ok skips the inbound copy and is not an error.
 * Bounce is 0x120 bytes, one for the whole module.
 *
 * Syscall -22 (EINVAL) if the size field of the user's command is >= 288.
 * The header is not written back.
 * Syscall -5 (EIO) if type != 'S', nr >= 13, or the table command's
 * low byte is not nr. The header is not written back.
 */
struct sfp_eeprom_ioc_hdr {
	int32_t status;
	uint32_t length;
	uint32_t buf;
};

#define SFP_EEPROM_HDR_SIZE		12u
#define SFP_EEPROM_BOUNCE_SIZE		0x120u
#define SFP_EEPROM_IOC_MAXSIZE		288u
#define SFP_EEPROM_BLOCK_SIZE		0x104u
#define SFP_EEPROM_NR_COUNT		13
#define SFP_EEPROM_IOC_TYPE		0x53u

/* Handler status rides in the header. These are not errno. */
#define SFP_EEPROM_ST_OK		0
#define SFP_EEPROM_ST_RANGE		(-3)

/* Syscall errno values the daemon already distinguishes. */
#define SFP_EEPROM_SYS_BADSIZE		(-22)
#define SFP_EEPROM_SYS_BADCMD		(-5)

/*
 * Block commands (nr 0, 1, 4, 5, 6, 7, 9, 10): big-endian u16 length,
 * big-endian u16 offset, then payload. off+len >= 257 → status -3.
 * nr 6 and 7 return one byte 0 or 1 per offset and clear that seen bit.
 * nr 11 is not len/off: big-endian u16 index, u8 value, u8 mask.
 * Index >= 256 → status -3.
 *   data = (data & ~mask) | (value & mask). Does not touch seen bits.
 * nr 12: one byte, stored as 0 or 1 in processing_enable (any non-zero
 * is 1). The flag is global; the daemon sends it on minor 0.
 * nr 8: no payload. Returns 0. The minor already selected the instance.
 */
#define SFP_EEPROM_IOC_SET_DATA		0x81045300u /* nr 0, size_out 0x104 */
#define SFP_EEPROM_IOC_GET_DATA		0xc1045301u /* nr 1, out 4, in 0x104 */
#define SFP_EEPROM_IOC_SET_ADDR		0x80015302u /* nr 2, 1 byte */
#define SFP_EEPROM_IOC_GET_ADDR		0x40015303u /* nr 3, 1 byte */
#define SFP_EEPROM_IOC_WP_ON		0x80045304u /* nr 4, wp = 0xFF */
#define SFP_EEPROM_IOC_WP_OFF		0x80045305u /* nr 5, wp = 0x00 */
#define SFP_EEPROM_IOC_WR_SEEN		0xc1045306u /* nr 6 */
#define SFP_EEPROM_IOC_RD_SEEN		0xc1045307u /* nr 7 */
#define SFP_EEPROM_IOC_CURRENT		0x20005308u /* nr 8, stub */
#define SFP_EEPROM_IOC_SET_WP		0x81045309u /* nr 9, write wp[] */
#define SFP_EEPROM_IOC_GET_WP		0xc104530au /* nr 10, read wp[] */
#define SFP_EEPROM_IOC_MASKED		0x8004530bu /* nr 11 */
#define SFP_EEPROM_IOC_PROCESSING	0x8001530cu /* nr 12 */

#define SFP_EEPROM_IOC_WRITE_BIT	0x80000000u
#define SFP_EEPROM_IOC_READ_BIT		0x40000000u

/* Big-endian u16 helpers. Explicit bytes, matching the factory lbu/sll. */
static inline uint16_t sfp_eeprom_be16_load(const uint8_t *p)
	__attribute__((unused));
static inline uint16_t sfp_eeprom_be16_load(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline void sfp_eeprom_be16_store(uint8_t *p, uint16_t v)
	__attribute__((unused));
static inline void sfp_eeprom_be16_store(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

#endif /* SFP_EEPROM_H */
