# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
# Host test:  make -C gpon-sfp-eeprom/fw test
# VPE image:  make -C gpon-sfp-eeprom/fw firmware
# The OpenWrt package passes CROSS_CC. A manual firmware build finds the
# OpenWrt 24kc toolchain next to this feed. CC from the environment is ignored.

override HOSTCC := gcc
FW_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

ifeq ($(origin CROSS_CC), undefined)
  CROSS_CC := $(firstword $(wildcard \
	$(FW_DIR)../../../openwrt-25.12/staging_dir/toolchain-mips_24kc_gcc-*/bin/mips-openwrt-linux-musl-gcc))
endif
ifeq ($(origin CROSS_OBJCOPY), undefined)
  CROSS_OBJCOPY := $(patsubst %-gcc,%-objcopy,$(CROSS_CC))
endif
ifeq ($(origin CROSS_OBJDUMP), undefined)
  CROSS_OBJDUMP := $(patsubst %-gcc,%-objdump,$(CROSS_CC))
endif
ifeq ($(origin CROSS_SIZE), undefined)
  CROSS_SIZE := $(patsubst %-gcc,%-size,$(CROSS_CC))
endif

override HOST_CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -DHOST_TEST \
	-I../include -I.

# User-required: -march=24kc -EB -nostdlib -ffreestanding.
# -G 0 and -mno-abicalls keep every address absolute at 0x83f00000.
override FW_CFLAGS := -march=24kc -mabi=32 -EB -msoft-float -G 0 \
	-mno-abicalls -fno-pic -ffreestanding -fno-builtin \
	-fno-stack-protector -fno-asynchronous-unwind-tables \
	-ffunction-sections -fdata-sections \
	-Wall -Wextra -Werror -Os -std=gnu11 \
	-I../include -I.
override FW_LDFLAGS := -nostdlib -static -no-pie -Wl,-T,vpe.ld -Wl,-EB \
	-Wl,--build-id=none -Wl,-e,_start -Wl,--gc-sections

.PHONY: test firmware clean

test: test_i2c test_vpe_limit test_tc_sample
	./test_i2c
	./test_vpe_limit
	./test_tc_sample

test_i2c: test_i2c.c i2c_engine.c i2c_engine.h ../include/sfp_eeprom.h
	$(HOSTCC) $(HOST_CFLAGS) -o $@ test_i2c.c i2c_engine.c

test_vpe_limit: test_vpe_limit.c ../include/sfp_eeprom.h
	$(HOSTCC) $(HOST_CFLAGS) -o $@ test_vpe_limit.c

test_tc_sample: test_tc_sample.c ../include/sfp_eeprom.h
	$(HOSTCC) $(HOST_CFLAGS) -o $@ test_tc_sample.c

firmware: sfp_eeprom_vpe.bin

sfp_eeprom_vpe.elf: start.S sfp_vpe.c i2c_engine.c i2c_engine.h vpe.ld \
		../include/sfp_eeprom.h
	@test -n "$(CROSS_CC)" || { echo "CROSS_CC is empty" >&2; exit 1; }
	$(CROSS_CC) $(FW_CFLAGS) $(FW_LDFLAGS) -o $@ start.S sfp_vpe.c i2c_engine.c

sfp_eeprom_vpe.bin: sfp_eeprom_vpe.elf
	$(CROSS_OBJCOPY) -O binary -R .reginfo -R .MIPS.abiflags $< $@
	@echo "firmware bytes: $$(wc -c < $@)"
	$(CROSS_SIZE) $<

clean:
	rm -f test_i2c test_vpe_limit test_tc_sample sfp_eeprom_vpe.elf sfp_eeprom_vpe.bin
