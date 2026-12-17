# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=rm2100-hnat
PKG_VERSION:=5.10.109
PKG_RELEASE:=2
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_PARALLEL:=1
PKG_FILE_DEPENDS:=$(INCLUDE_DIR)/rm2100-hnat-wifi.h

RM2100_SDK_SUBDIR:=target/linux/ramips/files/drivers/net/ethernet/mediateksdk/mtk_hnat
include $(INCLUDE_DIR)/rm2100-sdk.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/rm2100-hnat
  SUBMENU:=Network Devices
  TITLE:=MediaTek SDK hardware NAT for Redmi AC2100
  DEPENDS:=@TARGET_ramips_mt7621_DEVICE_xiaomi_redmi-router-ac2100 +kmod-nf-conntrack
  KCONFIG:=CONFIG_RM2100_SDK_HNAT=y CONFIG_NETFILTER_EGRESS=y
  FILES:=$(PKG_BUILD_DIR)/mtkhnat.ko
  AUTOLOAD:=$(call AutoLoad,55,mtkhnat)
endef

define Build/Compile
	+$(KERNEL_MAKE) $(PKG_JOBS) M="$(PKG_BUILD_DIR)" \
		RM2100_INCDIR="$(TOPDIR)/include" modules
endef

$(eval $(call KernelPackage,rm2100-hnat))
