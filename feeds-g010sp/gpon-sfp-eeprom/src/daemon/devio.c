/* SPDX-License-Identifier: GPL-2.0-only */
#define _DEFAULT_SOURCE
#include "devio.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <sys/ioctl.h>

/* Same layout as struct optic_exchange and struct fio_exchange on o32. */
struct sfp_xchg {
	int32_t error;
	uint32_t length;
	uint32_t p_data;
};

_Static_assert(offsetof(struct sfp_xchg, error) == 0, "xchg.error");
_Static_assert(offsetof(struct sfp_xchg, length) == 4, "xchg.length");
_Static_assert(offsetof(struct sfp_xchg, p_data) == 8, "xchg.p_data");
_Static_assert(sizeof(struct sfp_xchg) == 12, "xchg");

static uint32_t ptr_u32(const void *p)
{
	return (uint32_t)(uintptr_t)p;
}

int sfp_ee_ioc(int fd, uint32_t cmd, void *buf, uint32_t len)
{
	struct sfp_eeprom_ioc_hdr hdr;
	int rc;

	memset(&hdr, 0, sizeof hdr);
	hdr.length = len;
	hdr.buf = buf ? ptr_u32(buf) : 0;
	rc = ioctl(fd, cmd, &hdr);
	if (rc != 0)
		return -1;
	return hdr.status;
}

static int block_set(int fd, uint32_t cmd, uint16_t off, const uint8_t *src,
		     uint16_t len)
{
	struct sfp_eeprom_block blk;

	if ((unsigned)off + len > SFP_EEPROM_IMAGE_SIZE)
		return -3;
	memset(&blk, 0, sizeof blk);
	blk.len_hi = (uint8_t)(len >> 8);
	blk.len_lo = (uint8_t)len;
	blk.off_hi = (uint8_t)(off >> 8);
	blk.off_lo = (uint8_t)off;
	if (len && src)
		memcpy(blk.data, src, len);
	return sfp_ee_ioc(fd, cmd, &blk, SFP_EEPROM_BLOCK_SIZE);
}

static int block_get(int fd, uint32_t cmd, uint16_t off, uint8_t *dst,
		     uint16_t len)
{
	struct sfp_eeprom_block blk;
	int rc;

	if ((unsigned)off + len > SFP_EEPROM_IMAGE_SIZE)
		return -3;
	memset(&blk, 0, sizeof blk);
	blk.len_hi = (uint8_t)(len >> 8);
	blk.len_lo = (uint8_t)len;
	blk.off_hi = (uint8_t)(off >> 8);
	blk.off_lo = (uint8_t)off;
	rc = sfp_ee_ioc(fd, cmd, &blk, SFP_EEPROM_BLOCK_SIZE);
	if (rc == 0 && dst && len)
		memcpy(dst, blk.data, len);
	return rc;
}

int sfp_ee_set_image(int fd, const uint8_t img[SFP_EEPROM_IMAGE_SIZE])
{
	return block_set(fd, SFP_EEPROM_IOC_SET_IMAGE, 0, img,
			  SFP_EEPROM_IMAGE_SIZE);
}

int sfp_ee_get_image(int fd, uint8_t img[SFP_EEPROM_IMAGE_SIZE])
{
	return block_get(fd, SFP_EEPROM_IOC_GET_IMAGE, 0, img,
			  SFP_EEPROM_IMAGE_SIZE);
}

int sfp_ee_read(int fd, uint16_t off, uint8_t *dst, uint16_t len)
{
	return block_get(fd, SFP_EEPROM_IOC_GET_IMAGE, off, dst, len);
}

int sfp_ee_write(int fd, uint16_t off, const uint8_t *src, uint16_t len)
{
	return block_set(fd, SFP_EEPROM_IOC_SET_IMAGE, off, src, len);
}

int sfp_ee_set_addr(int fd, uint8_t addr)
{
	return sfp_ee_ioc(fd, SFP_EEPROM_IOC_SET_ADDR, &addr, 1);
}

int sfp_ee_get_addr(int fd, uint8_t *addr)
{
	uint8_t b = 0;
	int rc = sfp_ee_ioc(fd, SFP_EEPROM_IOC_GET_ADDR, &b, 1);

	if (rc == 0 && addr)
		*addr = b;
	return rc;
}

int sfp_ee_set_wp(int fd, const uint8_t wp[SFP_EEPROM_IMAGE_SIZE])
{
	return block_set(fd, SFP_EEPROM_IOC_SET_WP, 0, wp, SFP_EEPROM_IMAGE_SIZE);
}

int sfp_ee_masked(int fd, uint16_t index, uint8_t value, uint8_t mask)
{
	struct sfp_eeprom_masked m;

	m.index_hi = (uint8_t)(index >> 8);
	m.index_lo = (uint8_t)index;
	m.value = value;
	m.mask = mask;
	return sfp_ee_ioc(fd, SFP_EEPROM_IOC_MASKED_SET, &m, 4);
}

int sfp_ee_seen(int fd, int is_wr, uint8_t flags[SFP_EEPROM_IMAGE_SIZE])
{
	uint32_t cmd = is_wr ? SFP_EEPROM_IOC_WR_SEEN : SFP_EEPROM_IOC_RD_SEEN;

	return block_get(fd, cmd, 0, flags, SFP_EEPROM_IMAGE_SIZE);
}

int sfp_ee_proc(int fd, int enable)
{
	uint8_t b = enable ? 1 : 0;

	return sfp_ee_ioc(fd, SFP_EEPROM_IOC_PROC_EN, &b, 1);
}

int sfp_dev_ioctl(int fd, unsigned long cmd, void *arg, uint32_t len)
{
	struct sfp_xchg ex;
	int rc;

	/* Factory zeroes the user buffer only for a MIPS _IOC_READ (dir 2). */
	if (((cmd >> 29) & 7u) == 2u && arg != NULL && len != 0)
		memset(arg, 0, len);
	ex.error = 0;
	ex.length = len;
	ex.p_data = arg ? (uint32_t)(uintptr_t)arg : 0;
	rc = ioctl(fd, cmd, &ex);
	if (rc == -1)
		rc = -errno;
	return sfp_xchg_result(rc, ex.error);
}
