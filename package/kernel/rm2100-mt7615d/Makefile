# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=rm2100-mt7615d
PKG_VERSION:=5.1.0.0
PKG_RELEASE:=3
PKG_BUILD_PARALLEL:=1
PKG_EXTMOD_SUBDIRS:=mt_wifi_ap
PKG_CONFIG_DEPENDS:=CONFIG_PACKAGE_kmod-rm2100-hnat
PKG_BUILD_DEPENDS:=PACKAGE_kmod-rm2100-hnat:rm2100-hnat
PKG_FILE_DEPENDS:=$(INCLUDE_DIR)/rm2100-wext.h $(INCLUDE_DIR)/rm2100-wifi-hnat.h
RM2100_WIFI_HNAT:=$(if $(filter y m,$(CONFIG_PACKAGE_kmod-rm2100-hnat)),y)
PKG_FILE_DEPENDS+=$(if $(RM2100_WIFI_HNAT),$(INCLUDE_DIR)/rm2100-hnat-wifi.h)

RM2100_SDK_SUBDIR:=package/emortal/mt-drivers/mt7615d/src
include $(INCLUDE_DIR)/rm2100-sdk.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/rm2100-mt7615d
  SUBMENU:=Wireless Drivers
  TITLE:=MediaTek MT7615D for Redmi Router AC2100
  DEPENDS:=@TARGET_ramips_mt7621_DEVICE_xiaomi_redmi-router-ac2100 \
	$(if $(RM2100_WIFI_HNAT),+kmod-rm2100-hnat)
  KCONFIG:=CONFIG_RM2100_WEXT=y
  CONFLICTS:=kmod-mt7615e kmod-mt7615-firmware
  FILES:=$(PKG_BUILD_DIR)/mt_wifi_ap/mt_wifi.ko
endef

define Build/Compile
	+$(KERNEL_MAKE) $(PKG_JOBS) \
		M="$(PKG_BUILD_DIR)/mt_wifi_ap" \
		RM2100_INCDIR="$(TOPDIR)/include" \
		RM2100_WIFI_HNAT="$(RM2100_WIFI_HNAT)" \
		modules
endef

$(eval $(call KernelPackage,rm2100-mt7615d))
