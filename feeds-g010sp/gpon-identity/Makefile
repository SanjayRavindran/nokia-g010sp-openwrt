# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-identity
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_LICENSE_FILES:=LICENSE

include $(INCLUDE_DIR)/package.mk

define Package/gpon-identity
  SECTION:=net
  CATEGORY:=Network
  TITLE:=GPON ONU identity (factory env + UCI)
  DEPENDS:=+uci +uboot-envtools
endef

define Package/gpon-identity/description
  Read factory ONU identity from the U-Boot environment, apply validated
  UCI overrides from /etc/config/gpon, and write /var/run/gpon/identity
  for the ONU driver (PLOAM serial and password) and omcid (ONT-G,
  ONT2-G, software image).
endef

define Package/gpon-identity/conffiles
/etc/config/gpon
endef

define Build/Prepare
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./src/identity.h ./src/identity.c ./src/main.c $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_CPPFLAGS) -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
		-o $(PKG_BUILD_DIR)/gpon-identity \
		$(PKG_BUILD_DIR)/identity.c $(PKG_BUILD_DIR)/main.c \
		$(TARGET_LDFLAGS)
endef

define Package/gpon-identity/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-identity $(1)/usr/sbin/gpon-identity
	$(INSTALL_DIR) $(1)/usr/share/gpon-identity
	$(INSTALL_BIN) ./files/apply-macs.sh $(1)/usr/share/gpon-identity/apply-macs.sh
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/gpon-identity.init $(1)/etc/init.d/gpon-identity
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/gpon.config $(1)/etc/config/gpon
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/50-gpon-identity.defaults $(1)/etc/uci-defaults/50-gpon-identity
	$(INSTALL_DIR) $(1)/etc/hotplug.d/iface $(1)/etc/hotplug.d/net
	$(INSTALL_DATA) ./files/50-gpon-identity.hotplug $(1)/etc/hotplug.d/iface/50-gpon-identity
	$(INSTALL_DATA) ./files/10-gpon-lct-mac.hotplug $(1)/etc/hotplug.d/net/10-gpon-lct-mac
endef

$(eval $(call BuildPackage,gpon-identity))
