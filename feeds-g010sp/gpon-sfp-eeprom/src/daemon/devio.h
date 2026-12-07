/* SPDX-License-Identifier: GPL-2.0-only */
/* Ioctl numbers are the MIPS commands from G5 §8.5. The ONU driver
 * dispatches on type and nr only, then copies the table's size_out
 * (not the size encoded in the command). Dying gasp encodes 20 and
 * the struct is 16; GPE 0x6B/0x6C encode 20 and the structs are 24.
 * Callers pass the struct, not the encoded size. */
#ifndef SFP_DEVIO_H
#define SFP_DEVIO_H

#include "sfp_eeprom.h"

#include <stdint.h>

#define SFP_EEPROM_IMAGE_SIZE 256u
#define SFP_EEPROM_IOC_SET_IMAGE SFP_EEPROM_IOC_SET_DATA
#define SFP_EEPROM_IOC_GET_IMAGE SFP_EEPROM_IOC_GET_DATA
#define SFP_EEPROM_IOC_WP_SET SFP_EEPROM_IOC_WP_ON
#define SFP_EEPROM_IOC_WP_CLEAR SFP_EEPROM_IOC_WP_OFF
#define SFP_EEPROM_IOC_MASKED_SET SFP_EEPROM_IOC_MASKED
#define SFP_EEPROM_IOC_PROC_EN SFP_EEPROM_IOC_PROCESSING

struct sfp_eeprom_block {
	uint8_t len_hi, len_lo, off_hi, off_lo;
	uint8_t data[SFP_EEPROM_IMAGE_SIZE];
};

struct sfp_eeprom_masked {
	uint8_t index_hi, index_lo, value, mask;
};

#define SFP_DEV_OPTIC		"/dev/optic0"
#define SFP_DEV_ONU		"/dev/onu0"

#define SFP_IOC_LASER_TEMP	0x4002cb03u /* FIO_MM_LASER_TEMPERATURE_GET */
#define SFP_IOC_VCC		0x4004cb0au /* MM nr 10, size 4; not in 4.5.0 */
#define SFP_IOC_TX_STATUS	0x4018cf0du /* FIO_BOSA_TX_STATUS_GET, 0x18 */
#define SFP_IOC_RX_STATUS	0x4020cf0cu /* FIO_BOSA_RX_STATUS_GET, 0x20 */
#define SFP_IOC_BERT_STATUS	0x400ccd05u /* FIO_BERT_STATUS_GET */
#define SFP_IOC_TX_ENABLE	0x2000cf06u /* FIO_BOSA_TX_ENABLE */
#define SFP_IOC_TX_DISABLE	0x2000cf07u /* FIO_BOSA_TX_DISABLE */
#define SFP_IOC_OPTIC_FIFO	0x4010dc00u /* FIO_OPTIC_EVENT_FIFO, 16 bytes */
#define SFP_IOC_OPTIC_SET	0x8004dc01u /* FIO_OPTIC_EVENT_SET */
#define SFP_IOC_ONU_ENABLE	0x800402c9u /* FIO_ONU_EVENT_ENABLE_SET */
#define SFP_IOC_ONU_FIFO	0x400802c8u /* FIO_ONU_EVENT_FIFO; buffer 0x7c8 */
#define SFP_IOC_PLOAM_STATE	0x400c0604u /* FIO_PLOAM_STATE_GET */
#define SFP_IOC_DG_SET		0x80140307u /* factory cmd; size_in is 16 */
#define SFP_IOC_DG_GET		0x40140308u /* factory cmd; size_out is 16 */
#define SFP_IOC_GPE_WR		0x8014046bu /* nr 0x6B; size_in 8, size_out 24 */
#define SFP_IOC_GPE_RD		0x4014046cu /* nr 0x6C; size_out is 24 */
#define SFP_IOC_ONU15		0x8004010fu /* type 1 nr 15, absent in 4.5.0 */
#define SFP_ONU_FIFO_BYTES	0x7c8u
#define SFP_ONU_EVENT_TOD	0x00080000u

int sfp_ee_ioc(int fd, uint32_t cmd, void *buf, uint32_t len);
int sfp_ee_set_image(int fd, const uint8_t img[SFP_EEPROM_IMAGE_SIZE]);
int sfp_ee_get_image(int fd, uint8_t img[SFP_EEPROM_IMAGE_SIZE]);
int sfp_ee_read(int fd, uint16_t off, uint8_t *dst, uint16_t len);
int sfp_ee_write(int fd, uint16_t off, const uint8_t *src, uint16_t len);
int sfp_ee_set_addr(int fd, uint8_t addr);
int sfp_ee_get_addr(int fd, uint8_t *addr);
int sfp_ee_set_wp(int fd, const uint8_t wp[SFP_EEPROM_IMAGE_SIZE]);
int sfp_ee_masked(int fd, uint16_t index, uint8_t value, uint8_t mask);
int sfp_ee_seen(int fd, int is_wr, uint8_t flags[SFP_EEPROM_IMAGE_SIZE]);
int sfp_ee_proc(int fd, int enable);

/* optic/onu ioctl. The argument is the 12-byte exchange (s32 error, u32
 * length, u32 pointer), same as the factory wrapper and as optic_iocmd.
 * `len` is the payload size and is what the driver compares; it is not
 * always the size encoded in `cmd` (the ONU FIFO cmd says 8 and the
 * buffer is 0x7c8). A READ cmd zeroes `len` bytes first.
 * Returns min(syscall, exchange.error), with -1 mapped through errno.
 * -4802 passes through: musl only folds -4095..-1 into errno. */
static inline int sfp_xchg_result(int syscall_rc, int ex_error)
{
	if (ex_error < syscall_rc)
		return ex_error;
	return syscall_rc;
}

int sfp_dev_ioctl(int fd, unsigned long cmd, void *arg, uint32_t len);

#endif
