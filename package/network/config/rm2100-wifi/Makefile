# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=rm2100-wifi
PKG_VERSION:=1.0
PKG_RELEASE:=6

RM2100_SDK_SUBDIR:=package/emortal/mt-drivers/mt_wifi/files
include $(INCLUDE_DIR)/rm2100-sdk.mk
include $(INCLUDE_DIR)/package.mk

define Package/rm2100-wifi
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Redmi AC2100 MediaTek dual-radio Wi-Fi
  DEPENDS:=@TARGET_ramips_mt7621_DEVICE_xiaomi_redmi-router-ac2100 \
    +kmod-rm2100-mt7603e +kmod-rm2100-mt7615d +rm2100-bndstrg \
    +wifi-scripts +wireless-tools +ucode-mod-digest +ucode-mod-fs +ucode-mod-uci \
    +flock +luci-mod-network +libiw +libjson-c
  CONFLICTS:=kmod-mt7603 kmod-mt7615e kmod-mt7615-firmware
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra \
		-o $(PKG_BUILD_DIR)/rm2100-wifi-status $(PKG_BUILD_DIR)/status.c \
		$(TARGET_LDFLAGS) -liw -ljson-c
endef

define Package/rm2100-wifi/install
	$(CP) ./files/. $(1)/
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/rm2100-wifi-status $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/lib/netifd/wireless/mtwifi.sh $(1)/lib/netifd/wireless/
	$(INSTALL_DIR) $(1)/usr/libexec/rm2100
	$(INSTALL_BIN) ./files/usr/libexec/rm2100/mt7615-irq $(1)/usr/libexec/rm2100/
	$(INSTALL_DIR) $(1)/etc_ro/Wireless/RT2860AP
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/SingleSKU.dat $(PKG_BUILD_DIR)/SingleSKU_BF.dat \
		$(1)/etc_ro/Wireless/RT2860AP/
	$(LN) /var/run/rm2100 $(1)/etc/wireless/mt7615
endef

# 保留 luci-mod-network 的菜单和路由，仅替换本机使用的无线页面。
define Package/rm2100-wifi/install-overlay
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view/network
	$(INSTALL_DATA) ./wireless.js $(1)/www/luci-static/resources/view/network/
endef

$(eval $(call BuildPackage,rm2100-wifi))
