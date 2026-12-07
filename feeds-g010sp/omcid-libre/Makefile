# SPDX-License-Identifier: GPL-2.0-only
# Host: `make -C omcid-libre test` (TOPDIR empty).
# OpenWrt exports TOPDIR before evaluating this file.

ifeq ($(TOPDIR),)

CC ?= gcc
CFLAGS := -std=c11 -Wall -Wextra -Werror -g -D_GNU_SOURCE -Isrc \
	-DLINUX -I../gpon-onu-drv/src/src/include
SAN := -fsanitize=address,undefined
SRC := src/codec.c src/crc.c src/apply.c src/classes.c src/mib.c src/swdl.c src/pm.c \
	src/transport.c src/ioctl_xport.c \
	src/identity.c src/init.c src/init_ioctl.c \
	src/gpe.c
BUILD := build

.PHONY: test fuzz clean

test: $(BUILD)/phase1a $(BUILD)/omcid-libre $(BUILD)/phase1b $(BUILD)/phase1b_gpe $(BUILD)/replay_antel $(BUILD)/airtel_veip $(BUILD)/swdl $(BUILD)/g988_full
	sh tests/lct_reload.sh
	$(BUILD)/swdl
	$(BUILD)/phase1a testdata/custom.ini $(BUILD)/omcid-libre
	$(BUILD)/phase1b testdata/custom.ini
	$(BUILD)/phase1b_gpe testdata/custom.ini
	$(BUILD)/replay_antel
	$(BUILD)/replay_antel --voice-bp
	$(BUILD)/airtel_veip
	$(BUILD)/g988_full
	@if command -v clang >/dev/null 2>&1; then $(MAKE) --no-print-directory fuzz; \
	else echo "clang missing: libFuzzer skipped"; fi

$(BUILD)/omcid-libre: $(SRC) src/main.c src/omci.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) src/main.c

$(BUILD)/swdl: $(SRC) tests/swdl.c src/omci.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) tests/swdl.c

$(BUILD)/phase1a: $(SRC) tests/phase1a.c src/omci.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) tests/phase1a.c

$(BUILD)/phase1b: $(SRC) tests/phase1b.c src/omci.h src/init.h src/identity.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -Wl,--wrap=ioctl -o $@ $(SRC) tests/phase1b.c

$(BUILD)/phase1b_gpe: $(SRC) tests/phase1b_gpe.c src/omci.h src/gpe.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) tests/phase1b_gpe.c

$(BUILD)/replay_antel: $(SRC) src/main.c tests/replay_antel.c src/omci.h src/gpe.h tools/mib2omci.py
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DOMCID_NO_MAIN -Wl,--wrap=ioctl -o $@ $(SRC) src/main.c tests/replay_antel.c

$(BUILD)/airtel_veip: $(SRC) tests/airtel_veip.c src/omci.h src/gpe.h src/identity.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) tests/airtel_veip.c

$(BUILD)/g988_full: $(SRC) tests/g988_full.c src/omci.h src/gpe.h
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ $(SRC) tests/g988_full.c

$(BUILD)/fuzz_codec: $(SRC) tests/fuzz_codec.c src/omci.h
	mkdir -p $(BUILD)
	clang -std=c11 -Wall -Wextra -Werror -g -O1 -D_GNU_SOURCE -Isrc \
		-DLINUX -I../gpon-onu-drv/src/src/include \
		-fsanitize=fuzzer,address,undefined \
		-o $@ $(SRC) tests/fuzz_codec.c

fuzz: $(BUILD)/fuzz_codec
	$(BUILD)/fuzz_codec -runs=100000 -max_len=64

clean:
	rm -rf $(BUILD)

else

include $(TOPDIR)/rules.mk

PKG_NAME:=omcid-libre
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

ONU_INC:=$(CURDIR)/../gpon-onu-drv/src/src/include

define Package/omcid-libre
  SECTION:=net
  CATEGORY:=Network
  TITLE:=OMCI daemon (arranque ONU, identidad, servicio)
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu +gpon-identity +rpcd
endef

define Package/omcid-libre/conffiles
/etc/config/omcid
/etc/omcid-libre/custom.ini
endef

define Package/omcid-libre/description
  OMCI daemon in C11. Starts the ONU with the 4.5.0 ioctls, loads the identity
  from /var/run/gpon/identity and answers OMCI. It does not enable the laser TX:
  the driver's PLOAM FSM does that, and the line stays off unless
  option line_enable '1' is set in /etc/config/omcid.
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/src
	$(CP) $(CURDIR)/src/*.c $(CURDIR)/src/*.h $(PKG_BUILD_DIR)/src/
	$(CP) $(CURDIR)/LICENSE $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -static-libgcc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
		-DLINUX -I$(ONU_INC) -I$(PKG_BUILD_DIR)/src \
		-o $(PKG_BUILD_DIR)/omcid-libre \
		$(PKG_BUILD_DIR)/src/codec.c \
		$(PKG_BUILD_DIR)/src/crc.c \
		$(PKG_BUILD_DIR)/src/apply.c \
		$(PKG_BUILD_DIR)/src/classes.c \
		$(PKG_BUILD_DIR)/src/mib.c \
		$(PKG_BUILD_DIR)/src/swdl.c src/pm.c \
		$(PKG_BUILD_DIR)/src/transport.c \
		$(PKG_BUILD_DIR)/src/ioctl_xport.c \
		$(PKG_BUILD_DIR)/src/identity.c \
		$(PKG_BUILD_DIR)/src/init.c \
		$(PKG_BUILD_DIR)/src/init_ioctl.c \
		$(PKG_BUILD_DIR)/src/gpe.c \
		$(PKG_BUILD_DIR)/src/main.c
	$(TARGET_CROSS)strip -o $(PKG_BUILD_DIR)/omcid-libre.stripped \
		$(PKG_BUILD_DIR)/omcid-libre
endef

define Package/omcid-libre/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/omcid-libre $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/etc/config $(1)/etc/omcid-libre $(1)/usr/libexec/rpcd
	$(INSTALL_BIN) ./files/omcid.init $(1)/etc/init.d/omcid
	$(INSTALL_CONF) ./files/omcid.config $(1)/etc/config/omcid
	$(INSTALL_DATA) ./testdata/custom.ini $(1)/etc/omcid-libre/custom.ini
	$(INSTALL_DATA) ./testdata/veip.ini $(1)/etc/omcid-libre/veip.ini
	$(INSTALL_DATA) ./testdata/pptp.ini $(1)/etc/omcid-libre/pptp.ini
	$(INSTALL_BIN) ./files/omcid.rpcd $(1)/usr/libexec/rpcd/omcid
endef

$(eval $(call BuildPackage,omcid-libre))

endif
