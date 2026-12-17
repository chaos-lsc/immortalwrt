# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=rm2100-mt7603e
PKG_VERSION:=4.1.2.0
PKG_RELEASE:=5
PKG_BUILD_PARALLEL:=1
PKG_EXTMOD_SUBDIRS:=mt7603_wifi_ap
PKG_CONFIG_DEPENDS:=CONFIG_PACKAGE_kmod-rm2100-hnat
PKG_BUILD_DEPENDS:=PACKAGE_kmod-rm2100-hnat:rm2100-hnat
PKG_FILE_DEPENDS:=$(INCLUDE_DIR)/rm2100-wext.h $(INCLUDE_DIR)/rm2100-wifi-hnat.h
RM2100_WIFI_HNAT:=$(if $(filter y m,$(CONFIG_PACKAGE_kmod-rm2100-hnat)),y)
PKG_FILE_DEPENDS+=$(if $(RM2100_WIFI_HNAT),$(INCLUDE_DIR)/rm2100-hnat-wifi.h)

RM2100_SDK_SUBDIR:=package/emortal/mt-drivers/mt7603e/src
include $(INCLUDE_DIR)/rm2100-sdk.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/rm2100-mt7603e
  SUBMENU:=Wireless Drivers
  TITLE:=MediaTek MT7603E 2.4 GHz AP driver for Redmi AC2100
  DEPENDS:=@TARGET_ramips_mt7621_DEVICE_xiaomi_redmi-router-ac2100 @PCI_SUPPORT \
	$(if $(RM2100_WIFI_HNAT),+kmod-rm2100-hnat)
  CONFLICTS:=kmod-mt7603
  KCONFIG:=CONFIG_RM2100_WEXT=y
  FILES:=$(PKG_BUILD_DIR)/mt7603_wifi_ap/mt7603e.ko
endef

define Build/Compile
	+$(KERNEL_MAKE) $(PKG_JOBS) M="$(PKG_BUILD_DIR)/mt7603_wifi_ap" \
		RM2100_INCDIR="$(TOPDIR)/include" RM2100_WIFI_HNAT="$(RM2100_WIFI_HNAT)" modules
endef

$(eval $(call KernelPackage,rm2100-mt7603e))
