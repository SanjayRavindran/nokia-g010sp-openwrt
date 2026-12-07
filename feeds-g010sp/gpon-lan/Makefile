# SPDX-License-Identifier: GPL-2.0-only
# Host test: `make -C gpon-lan/tests test`.
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-lan
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/package.mk

ONU_INC:=$(CURDIR)/../gpon-onu-drv/src/src/include

define Package/gpon-lan
  SECTION:=net
  CATEGORY:=Network
  TITLE:=GPON stick LAN (SGMII host link) bring-up
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu +omcid-libre
endef

define Package/gpon-lan/description
  Configures the LAN multiplexer and the SGMII port of mod_onu (4.5.0 LAN
  ioctl API) once omcid-libre has initialised the GPE, enables the port and
  hands the netdev MAC to the GPE, so lct0 passes traffic. It does not touch
  the PON side or the laser.
endef

define Package/gpon-lan/conffiles
/etc/config/gpon_lan
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) $(CURDIR)/src/gpon-lan.c $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
		-DLINUX -I$(ONU_INC) \
		-o $(PKG_BUILD_DIR)/gpon-lan $(PKG_BUILD_DIR)/gpon-lan.c \
		$(TARGET_LDFLAGS)
endef

define Package/gpon-lan/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-lan $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/gpon-lan.init $(1)/etc/init.d/gpon-lan
	$(INSTALL_CONF) ./files/gpon_lan.config $(1)/etc/config/gpon_lan
endef

$(eval $(call BuildPackage,gpon-lan))
