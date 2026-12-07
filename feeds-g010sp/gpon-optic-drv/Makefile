# SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-optic-drv
PKG_VERSION:=4.5.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only OR BSD-2-Clause
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

include $(INCLUDE_DIR)/kernel.mk
PKG_BUILD_DEPENDS:=ltq-osal

include $(INCLUDE_DIR)/package.mk

define KernelPackage/gpon-optic
  SUBMENU:=Other modules
  TITLE:=Falcon GPON optic driver
  DEPENDS:=@TARGET_lantiq_falcon
  FILES:=$(PKG_BUILD_DIR)/mod_optic.ko
  AUTOLOAD:=$(call AutoLoad,30,mod_optic)
endef

define KernelPackage/gpon-optic/description
  Lantiq GPON optic driver 4.5.0 (mod_optic.ko) built for Falcon A2x.
  Autoloaded first of the GPON drivers (30-, before mod_onu 31- and
  mod_onu_netdev 32-). Loading it does not turn the laser on.
  goi_init (opt-in, default off) leaves ENPD clear; the BOSA predriver
  is enabled on CALIBRATE to RUN and by bosa_tx_enable. PLOAM still
  calls optic_tx_enable only on the O7 edge. See PORT_NOTES.md.
endef

define Build/Prepare
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) ./src ./Kbuild $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		OPTIC_OSAL_INCLUDE="$(STAGING_DIR)/usr/include" \
		modules
endef

define Build/InstallDev
	$(INSTALL_DIR) $(1)/usr/include/optic_drv
	$(CP) $(PKG_BUILD_DIR)/src/include/*.h $(1)/usr/include/optic_drv/
endef

$(eval $(call KernelPackage,gpon-optic))
