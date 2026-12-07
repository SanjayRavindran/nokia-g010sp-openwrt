# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-onu-drv
PKG_VERSION:=4.5.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only OR BSD-2-Clause
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/kernel.mk
PKG_BUILD_DEPENDS:=ltq-osal

include $(INCLUDE_DIR)/package.mk

define KernelPackage/gpon-onu
  SUBMENU:=Other modules
  TITLE:=Falcon GPON ONU driver
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-optic
  FILES:=$(PKG_BUILD_DIR)/mod_onu.ko
  AUTOLOAD:=$(call AutoLoad,31,mod_onu)
endef

define KernelPackage/gpon-onu/description
  Lantiq GPON ONU driver 4.5.0 (mod_onu.ko) built for Falcon A2x.
  Autoloaded after mod_optic (31-). Depends on mod_optic exports
  (optic_tx_enable, optic_powerlevel_set, optic_ll_tx_*). Module parameter
  sgmii_pcs selects the SGMII PCS handling of the host link (default 3: autoneg with fallback).
endef

define KernelPackage/gpon-onu-netdev
  SUBMENU:=Other modules
  TITLE:=Falcon GPON ONU netdev
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu
  FILES:=$(PKG_BUILD_DIR)/mod_onu_netdev.ko
  AUTOLOAD:=$(call AutoLoad,32,mod_onu_netdev)
  MODPARAMS.mod_onu_netdev:=lct_uni_mask=8 lct_renumber=1
endef

define KernelPackage/gpon-onu-netdev/description
  Network driver for the GPON ONU (mod_onu_netdev.ko). Autoloaded after
  mod_onu (32-) with lct_uni_mask=8 lct_renumber=1: on the SFP stick the
  only populated LAN port is the SGMII one (UNI 3 in the 4.5.0 mux model) and
  it is exposed as lct0, next to wan, exc and the virtual LAN 4 host.
endef

define KernelPackage/gpon-onu-led-trigger
  SUBMENU:=Other modules
  TITLE:=Falcon GPON ONU LED trigger
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu
  FILES:=$(PKG_BUILD_DIR)/mod_onu_led_trigger.ko
endef

define KernelPackage/gpon-onu-led-trigger/description
  LED trigger for the GPON ONU (mod_onu_led_trigger.ko). Not autoloaded.
endef

define Package/gpon-onu-tools
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Falcon GPON ONU CLI and diagnostic tools (onu, gtop, gexdump)
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu +libpthread
endef

define Package/gpon-onu-tools/description
  Open-source Lantiq GPON ONU userspace utilities compiled from gpon-onu-drv:
  /usr/sbin/onu, /usr/sbin/gtop, /usr/sbin/gexdump, and /usr/sbin/gpon-sync
  (IEEE 1588v2 PTP/ToD 1PPS and ITU-T G.8261/G.8262 SyncE CLI).
endef

ONU_TOOLS_CFLAGS := $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
	-Wno-format-truncation -Wno-stringop-truncation -Wno-implicit-fallthrough \
	-DLINUX -DHAVE_CONFIG_H -include sys/select.h \
	-DINCLUDE_CLI_SUPPORT -DINCLUDE_CLI_DUMP_SUPPORT -DINCLUDE_PROCFS_SUPPORT \
	-I$(PKG_BUILD_DIR)/tools/onu -I$(PKG_BUILD_DIR)/src/include -I$(PKG_BUILD_DIR)/src

define Build/Prepare
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./src/src ./src/netdev ./src/led-trigger ./src/tools ./Kbuild $(PKG_BUILD_DIR)/
	printf '%s\n' \
		'#ifndef _ONU_CONTROL_CONFIG_H' \
		'#define _ONU_CONTROL_CONFIG_H' \
		'#define ENABLE_LINUX 1' \
		'#define INCLUDE_CLI_SUPPORT 1' \
		'#define INCLUDE_CLI_DUMP_SUPPORT 1' \
		'#define INCLUDE_PROCFS_SUPPORT 1' \
		'#define ONU_DEVICE_PSB980xx ONU_DEVICE_PSB98030' \
		'#define ONU_MAX_ETH_UNI 4' \
		'#define PACKAGE "gpon_onu_drv"' \
		'#define PACKAGE_VERSION "4.5.0"' \
		'#define VERSION "4.5.0"' \
		'#endif' > $(PKG_BUILD_DIR)/tools/onu/onu_control_config.h
endef

define Build/Configure
endef

define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		ONU_OSAL_INCLUDE="$(STAGING_DIR)/usr/include" \
		modules
	$(TARGET_CC) $(ONU_TOOLS_CFLAGS) \
		-o $(PKG_BUILD_DIR)/onu \
		$(PKG_BUILD_DIR)/tools/onu/onu_control.c \
		$(PKG_BUILD_DIR)/tools/onu/onu_control_cli.c \
		$(PKG_BUILD_DIR)/tools/onu/onu_control_rpc.c \
		$(TARGET_LDFLAGS)
	$(TARGET_CC) $(ONU_TOOLS_CFLAGS) \
		-I$(PKG_BUILD_DIR)/tools/gtop \
		-o $(PKG_BUILD_DIR)/gtop \
		$(PKG_BUILD_DIR)/tools/onu/onu_control_rpc.c \
		$(PKG_BUILD_DIR)/tools/gtop/tui.c \
		$(PKG_BUILD_DIR)/tools/gtop/gtop.c \
		$(PKG_BUILD_DIR)/tools/gtop/gpe_counter.c \
		$(PKG_BUILD_DIR)/tools/gtop/gtc_counter.c \
		$(PKG_BUILD_DIR)/tools/gtop/sce_counter.c \
		$(PKG_BUILD_DIR)/tools/gtop/dump.c \
		$(PKG_BUILD_DIR)/tools/gtop/common.c \
		$(TARGET_LDFLAGS) -lpthread
	$(TARGET_CC) $(ONU_TOOLS_CFLAGS) \
		-I$(PKG_BUILD_DIR)/tools/gexdump \
		-o $(PKG_BUILD_DIR)/gexdump \
		$(PKG_BUILD_DIR)/tools/gexdump/gexdump.c \
		$(TARGET_LDFLAGS)
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-DLINUX -I$(PKG_BUILD_DIR)/src/include \
		-o $(PKG_BUILD_DIR)/gpon-sync \
		$(PKG_BUILD_DIR)/tools/gpon_sync.c \
		$(TARGET_LDFLAGS)
endef

define Build/InstallDev
	$(INSTALL_DIR) $(1)/usr/include/onu_drv
	$(CP) $(PKG_BUILD_DIR)/src/include/*.h $(1)/usr/include/onu_drv/
endef

define Package/gpon-onu-tools/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/onu $(1)/usr/sbin/onu
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gtop $(1)/usr/sbin/gtop
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gexdump $(1)/usr/sbin/gexdump
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-sync $(1)/usr/sbin/gpon-sync
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d
	$(INSTALL_CONF) ./files/gpon_sync.config $(1)/etc/config/gpon_sync
	$(INSTALL_BIN) ./files/gpon-sync.init $(1)/etc/init.d/gpon-sync
endef

$(eval $(call KernelPackage,gpon-onu))
$(eval $(call KernelPackage,gpon-onu-netdev))
$(eval $(call KernelPackage,gpon-onu-led-trigger))
$(eval $(call BuildPackage,gpon-onu-tools))
