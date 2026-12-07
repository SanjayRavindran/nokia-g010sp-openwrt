# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-pe-firmware
PKG_VERSION:=7.5.3
PKG_RELEASE:=1
PKG_LICENSE:=Proprietary
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)

G010SP_FW_DIR?=$(TOPDIR)/local-blobs/firmware

include $(INCLUDE_DIR)/package.mk

define Package/gpon-pe-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=Nokia G-010S-P Falcon PE microcode (local stock extract, do not redistribute)
  DEPENDS:=@TARGET_lantiq_falcon
endef

define Build/Prepare
	@test -f "$(G010SP_FW_DIR)/sfu/falcon_gpe_fw.bin" || { \
		echo "ERROR: missing extracted stock firmware in $(G010SP_FW_DIR)/sfu/"; exit 1; }
	$(RM) -r $(PKG_BUILD_DIR)
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/gpon-pe-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/a2x $(1)/lib/firmware/sfu
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/falcon_gpe_fw.bin" $(1)/lib/firmware/a2x/falcon_gpe_fw.bin
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse0.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse1.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse2.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse3.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse4.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/sfu/tse5.bin" $(1)/lib/firmware/a2x/
	$(INSTALL_DATA) "$(G010SP_FW_DIR)/phy11g.bin" $(1)/lib/firmware/a2x/phy11g.bin
	$(LN) ../a2x/falcon_gpe_fw.bin $(1)/lib/firmware/sfu/falcon_gpe_fw.bin
endef

$(eval $(call BuildPackage,gpon-pe-firmware))
