# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-monit
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/package.mk

ONU_INC:=$(CURDIR)/../gpon-onu-drv/src/src/include
OPTIC_INC:=$(CURDIR)/../gpon-optic-drv/src/include

define Package/gpon-monit
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=GPON Falcon active fault monitor and health daemon (gpon-monit)
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu +kmod-gpon-optic
endef

define Package/gpon-monit/description
  Continuously monitors BOSA alarms, die/laser temperatures, VAPD DCDC,
  SGMII carrier, GPE/GTC health, and omcid-libre liveness, publishing
  /var/run/gpon-monit/status.json with safe auto_reboot=0 default.
endef

define Package/gpon-monit/conffiles
/etc/config/gpon_monit
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/src
	$(CP) $(CURDIR)/src/*.c $(PKG_BUILD_DIR)/src/
endef

define Build/Configure
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
		-DLINUX -I$(ONU_INC) -I$(OPTIC_INC) \
		-o $(PKG_BUILD_DIR)/gpon-monit \
		$(PKG_BUILD_DIR)/src/gpon_monit.c \
		$(TARGET_LDFLAGS)
endef

define Package/gpon-monit/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-monit $(1)/usr/sbin/gpon-monit
	$(INSTALL_BIN) ./files/gpon-monit.init $(1)/etc/init.d/gpon-monit
	$(INSTALL_CONF) ./files/gpon_monit.config $(1)/etc/config/gpon_monit
endef

$(eval $(call BuildPackage,gpon-monit))
