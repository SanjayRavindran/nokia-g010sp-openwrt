# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
SFP_EEPROM_MK := $(abspath $(lastword $(MAKEFILE_LIST)))
ONU_DRV_INC := $(abspath $(dir $(SFP_EEPROM_MK))/../gpon-onu-drv/src/src/include)
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-sfp-eeprom
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only OR BSD-2-Clause
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/gpon-sfp-eeprom
  SUBMENU:=Other modules
  TITLE:=Falcon SFP EEPROM VPE bridge
  DEPENDS:=@TARGET_lantiq_falcon
  FILES:=$(PKG_BUILD_DIR)/gpon_sfp_eeprom.ko
  AUTOLOAD:=$(call AutoProbe,gpon_sfp_eeprom)
endef

define KernelPackage/gpon-sfp-eeprom/description
  SFP EEPROM character devices (/dev/sfp_eeprom0/1) and the clean-room
  VPE1 I2C slave firmware (/lib/firmware/sfp_eeprom_vpe.bin).
  Needs CONFIG_MIPS_VPE_LOADER and CONFIG_IFX_VPE_EXT in the kernel
  (see openwrt-patches/0004) or the probe fails with -EOPNOTSUPP.
endef

define Package/sfp-eeprom
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SFP EEPROM userspace daemon
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-sfp-eeprom +libuci +libubox
endef

define Package/sfp-eeprom/description
  Fills the emulated SFP EEPROMs, programs the write-protect masks,
  enables the VPE1 slave and keeps the DDM page up to date.
endef

define Build/Prepare
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./gpon_sfp_eeprom.c ./Kbuild ./include ./fw ./src ./files \
		$(PKG_BUILD_DIR)/
	$(RM) -f $(PKG_BUILD_DIR)/fw/test_i2c $(PKG_BUILD_DIR)/fw/test_vpe_limit \
		$(PKG_BUILD_DIR)/fw/test_tc_sample \
		$(PKG_BUILD_DIR)/fw/*.elf \
		$(PKG_BUILD_DIR)/fw/*.bin
endef

define Build/Configure
endef

# The firmware is freestanding: it must NOT get TARGET_CFLAGS/LDFLAGS.
# fw/Makefile carries its own flags (-march=24kc -EB -nostdlib ...).
define Build/Compile
	+$(MAKE) -C $(PKG_BUILD_DIR)/fw firmware \
		STAGING_DIR="$(STAGING_DIR)" \
		CROSS_CC="$(TARGET_CROSS)gcc" \
		CROSS_OBJCOPY="$(TARGET_CROSS)objcopy" \
		CROSS_OBJDUMP="$(TARGET_CROSS)objdump" \
		CROSS_SIZE="$(TARGET_CROSS)size"
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
	+$(MAKE) -C $(PKG_BUILD_DIR)/src/daemon all \
		CC="$(TARGET_CC)" \
		CPPFLAGS="-I$(PKG_BUILD_DIR)/include -I$(ONU_DRV_INC) $(TARGET_CPPFLAGS)" \
		CFLAGS="$(TARGET_CFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS)"
endef

define Build/InstallDev
	$(INSTALL_DIR) $(1)/usr/include
	$(CP) ./include/sfp_eeprom.h $(1)/usr/include/
endef

define KernelPackage/gpon-sfp-eeprom/install
	$(INSTALL_DIR) $(1)/lib/firmware
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/fw/sfp_eeprom_vpe.bin \
		$(1)/lib/firmware/
endef

define Package/sfp-eeprom/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/src/daemon/sfp-eeprom $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/sfp-eeprom.init \
		$(1)/etc/init.d/sfp-eeprom
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/sfp_eeprom.config \
		$(1)/etc/config/sfp_eeprom
endef

define Package/sfp-eeprom/conffiles
/etc/config/sfp_eeprom
endef

$(eval $(call KernelPackage,gpon-sfp-eeprom))
$(eval $(call BuildPackage,sfp-eeprom))
