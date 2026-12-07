# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-igmp
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/package.mk

ONU_INC:=$(CURDIR)/../gpon-onu-drv/src/src/include

define Package/gpon-igmp
  SECTION:=net
  CATEGORY:=Network
  TITLE:=GPON Falcon hardware IGMPv2/v3 multicast snooping daemon (RFC 4541)
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-onu
endef

define Package/gpon-igmp/description
  Monitors IGMPv1/v2/v3 membership reports and leaves on the GPON LAN/LCT
  interface per RFC 4541, RFC 2236, and RFC 3376, programming Falcon GPE
  hardware multicast forwarding via FIO_GPE_SHORT_FWD_IPV4_MC_PORT_ADD/DELETE.
endef

define Package/gpon-igmp/conffiles
/etc/config/gpon_igmp
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/src
	$(CP) $(CURDIR)/src/*.c $(PKG_BUILD_DIR)/src/
endef

define Build/Configure
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE \
		-DLINUX -I$(ONU_INC) \
		-o $(PKG_BUILD_DIR)/gpon-igmp \
		$(PKG_BUILD_DIR)/src/gpon_igmp.c \
		$(TARGET_LDFLAGS)
endef

define Package/gpon-igmp/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-igmp $(1)/usr/sbin/gpon-igmp
	$(INSTALL_BIN) ./files/gpon-igmp.init $(1)/etc/init.d/gpon-igmp
	$(INSTALL_CONF) ./files/gpon_igmp.config $(1)/etc/config/gpon_igmp
endef

$(eval $(call BuildPackage,gpon-igmp))
