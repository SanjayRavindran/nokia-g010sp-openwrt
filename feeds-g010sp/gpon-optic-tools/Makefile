# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-optic-tools
PKG_VERSION:=4.5.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only OR BSD-2-Clause
PKG_LICENSE_FILES:=LICENSE
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/package.mk

OPTIC_INC:=$(CURDIR)/../gpon-optic-drv/src/include

define Package/gpon-optic-tools
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=GPON optic control, calibration, and monitor tools (optic, gpon-cal, otop)
  DEPENDS:=@TARGET_lantiq_falcon +kmod-gpon-optic
endef

define Package/gpon-optic-tools/description
  /usr/sbin/optic (4.5.0 control tool of mod_optic), /usr/sbin/gpon-cal
  (clean-room calibration/BERT/DDM CLI over mod_optic ioctls), /usr/sbin/otop
  (optical/BOSA/DCDC monitor), and boot-time GOI init configuration.
endef

define Package/gpon-optic-tools/conffiles
/etc/config/gpon_optic
/etc/optic/goi_table_laser_ref.csv
/etc/optic/goi_age
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/src
	$(CP) $(CURDIR)/src/*.c $(CURDIR)/src/*.h $(PKG_BUILD_DIR)/src/
	$(CP) $(CURDIR)/src/compat $(PKG_BUILD_DIR)/src/
	$(CP) $(CURDIR)/LICENSE $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra \
		-DLINUX -D_ISOC99_SOURCE \
		-I$(PKG_BUILD_DIR)/src/compat -I$(PKG_BUILD_DIR)/src -I$(OPTIC_INC) \
		-o $(PKG_BUILD_DIR)/optic \
		$(PKG_BUILD_DIR)/src/optic_control.c \
		$(PKG_BUILD_DIR)/src/optic_control_rpc.c \
		$(PKG_BUILD_DIR)/src/optic_control_cli.c \
		$(PKG_BUILD_DIR)/src/optic_apply.c \
		$(TARGET_LDFLAGS) -lm
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-DLINUX -I$(PKG_BUILD_DIR)/src/compat -I$(PKG_BUILD_DIR)/src -I$(OPTIC_INC) \
		-o $(PKG_BUILD_DIR)/gpon-cal \
		$(PKG_BUILD_DIR)/src/gpon_cal.c \
		$(TARGET_LDFLAGS) -lm
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-DLINUX -I$(PKG_BUILD_DIR)/src/compat -I$(PKG_BUILD_DIR)/src -I$(OPTIC_INC) \
		-o $(PKG_BUILD_DIR)/otop \
		$(PKG_BUILD_DIR)/src/otop.c \
		$(TARGET_LDFLAGS) -lm
endef

define Package/gpon-optic-tools/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/optic $(1)/usr/share/gpon-optic-tools $(1)/etc/uci-defaults
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/optic $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon-cal $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/otop $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/gpon-optic.init $(1)/etc/init.d/gpon-optic
	$(INSTALL_CONF) ./files/gpon_optic.config $(1)/etc/config/gpon_optic
	$(INSTALL_DATA) ./files/goi_defaults.config $(1)/usr/share/gpon-optic-tools/goi_defaults
	$(LN) /usr/share/gpon-optic-tools/goi_defaults $(1)/etc/config/goi_defaults
	$(INSTALL_DATA) ./files/optic/*.csv $(1)/etc/optic/
	$(INSTALL_BIN) ./files/60-gpon-optic-defaults $(1)/etc/uci-defaults/60-gpon-optic-defaults
	$(INSTALL_BIN) ./files/nokia-factory-cal.init $(1)/etc/init.d/nokia-factory-cal
endef

$(eval $(call BuildPackage,gpon-optic-tools))
