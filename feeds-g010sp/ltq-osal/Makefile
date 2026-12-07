# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=ltq-osal
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define Package/ltq-osal
  SECTION:=libs
  CATEGORY:=Libraries
  TITLE:=Header-only Linux compatibility layer for Falcon GPON drivers
  BUILDONLY:=1
endef

define Build/Prepare
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/include $(PKG_BUILD_DIR)/test
	$(CP) ./include/ifxos_*.h ./include/ifx_fifo.h $(PKG_BUILD_DIR)/include/
	$(CP) ./test/* $(PKG_BUILD_DIR)/test/
endef

define Build/Configure
endef

define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)/test" modules
endef

define Build/InstallDev
	$(INSTALL_DIR) $(1)/usr/include
	$(CP) $(PKG_BUILD_DIR)/include/ifxos_*.h $(PKG_BUILD_DIR)/include/ifx_fifo.h $(1)/usr/include/
endef

define Package/ltq-osal/install
endef

$(eval $(call BuildPackage,ltq-osal))
