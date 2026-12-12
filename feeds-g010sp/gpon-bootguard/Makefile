# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-bootguard
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/gpon-bootguard
  SECTION:=net
  CATEGORY:=Network
  TITLE:=U-Boot boot-count guard (marks healthy boots)
  DEPENDS:=+uboot-envtools +gpon-identity
endef

define Package/gpon-bootguard/description
  Clears the U-Boot bootcount after a healthy boot and arms the 3-strike limit.
  After 3 unhealthy boots U-Boot drops to a TFTP rescue (initramfs) boot.
endef

define Build/Prepare
endef
define Build/Configure
endef
define Build/Compile
endef

define Package/gpon-bootguard/install
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/usr/libexec
	$(INSTALL_BIN) ./files/gpon-bootguard.init $(1)/etc/init.d/gpon-bootguard
	$(INSTALL_BIN) ./files/gpon-bootguard.sh $(1)/usr/libexec/gpon-bootguard
endef

$(eval $(call BuildPackage,gpon-bootguard))
