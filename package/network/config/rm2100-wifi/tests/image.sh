#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# shellcheck shell=bash
set -euo pipefail
export LC_ALL=C
out=${1:-$PWD/bin/targets/ramips/mt7621}
tools=$PWD/staging_dir/host/bin
mkdir -p "$PWD/build_dir/rm2100"
dest=$(mktemp -d "$PWD/build_dir/rm2100/verify.XXXXXX")
export TMPDIR="$dest"
root=$dest/rootfs
pkg=package/network/config/rm2100-wifi
images=("$out"/*xiaomi_redmi-router-ac2100-squashfs-sysupgrade.bin)
test "${#images[@]}" -eq 1
image=${images[0]}
test -s "$image"
manifest=${image%-squashfs-sysupgrade.bin}.manifest
test -s "$manifest"
echo "$dest"
(cd "$out" && sha256sum --check --quiet sha256sums)
linux_dirs=(build_dir/target-mipsel*/linux-ramips_mt7621)
test "${#linux_dirs[@]}" -eq 1
linux_dir=${linux_dirs[0]}
abi_files=(staging_dir/target-mipsel*/kernel.version)
test "${#abi_files[@]}" -eq 1
kernel_abi=$(<"${abi_files[0]}")
[[ $kernel_abi =~ ^6\.18\.[0-9]+~[[:xdigit:]]{32}-r[0-9]+$ ]]
kernel_version=${kernel_abi%%~*}
kernel_build="$linux_dir/linux-$kernel_version"
kernel_config="$kernel_build/.config"
dtb="$linux_dir/image-mt7621_xiaomi_redmi-router-ac2100.dtb"
fe=/ethernet@1e100000
test "$(fdtget "$dtb" /hnat compatible)" = mediatek,mtk-hnat_v1
test "$(fdtget "$dtb" /hnat mediatek,eth)" = "$(fdtget "$dtb" "$fe" phandle)"
test "$(fdtget "$dtb" /hnat mtketh-max-gmac)" = 2
test "$(fdtget "$dtb" /hnat mtketh-ppe-num)" = 1
test "$(fdtget "$dtb" /hnat mtketh-lan)" = eth0
test "$(fdtget "$dtb" /hnat mtketh-ppd)" = eth0
test "$(fdtget "$dtb" /hnat mtketh-wan)" = wan
test "$(fdtget "$dtb" "$fe/mac@1" label)" = wan
for port in 2 3 4; do
	node="$fe/mdio-bus/switch@1f/ports/port@$port"
	test "$(fdtget "$dtb" "$node" label)" = "lan$((port - 1))"
	test "$(fdtget "$dtb" "$node" status)" = okay
done
for flag in RM2100_SDK_HNAT NETFILTER_EGRESS NETFILTER_FAMILY_BRIDGE NET_SWITCHDEV NF_CONNTRACK_MARK; do
	grep -Fx "CONFIG_$flag=y" "$kernel_config"
done
"$tools/fwtool" -i "$dest/metadata.json" "$image"
node "$pkg/tests/metadata.js" "$dest/metadata.json"
tar -xf "$image" -C "$dest"
sysupgrade=("$dest"/sysupgrade-*)
test "${#sysupgrade[@]}" -eq 1
kernel="${sysupgrade[0]}/kernel"
fs="${sysupgrade[0]}/root"
test -s "$kernel"
test -s "$fs"
cmp "$kernel" "$out"/*xiaomi_redmi-router-ac2100*squashfs-kernel1.bin
test "$(stat -c %s "$kernel")" -le $((4096*1024))
test "$(stat -c %s "$fs")" -le $((120320*1024))
stat -c '%n %s' "$kernel" "$fs"
# 仅提取检查所需的目录，避免创建特殊设备文件。
"$tools/unsquashfs4" -quiet -no-progress -d "$root" "$fs" etc etc_ro lib usr bin sbin www
test ! -e "$root/etc/config/wireless"
test "$(find "$root/etc/wireless" -type f -printf '%P\n')" = l1profile.dat
test "$(readlink "$root/etc/wireless/mt7615")" = /var/run/rm2100
test -x "$root/lib/netifd/wireless/mtwifi.sh"
test -x "$root/usr/sbin/iwpriv"
test -s "$root/usr/lib/ucode/digest.so"
qemu-mipsel -L "$root" -0 ash "$root/bin/busybox" -n "$root/lib/netifd/wireless/mtwifi.sh"
test -x "$root/usr/libexec/rm2100/mt7615-irq"
qemu-mipsel -L "$root" -0 ash "$root/bin/busybox" -n "$root/usr/libexec/rm2100/mt7615-irq"
test -x "$root/etc/init.d/rm2100-bndstrg"
test -x "$root/etc/rc.d/S10boot"
test -x "$root/etc/rc.d/S20network"
qemu-mipsel -L "$root" -0 ash "$root/bin/busybox" -n "$root/etc/uci-defaults/90-rm2100-wireless"
wireless="$root/www/luci-static/resources/view/network/wireless.js"
node --check "$wireless"
cmp "$pkg/wireless.js" "$wireless"
node "$pkg/tests/menu.js" "$root"
for name in etc/uci-defaults/90-rm2100-wireless etc/wireless/l1profile.dat \
	usr/share/rm2100/defaults.uc usr/share/rm2100/profile.uc usr/share/rm2100/reload.uc \
	lib/netifd/wireless/mtwifi.sh \
	usr/libexec/rm2100/mt7615-irq usr/share/rpcd/acl.d/rm2100-wifi.json; do
	cmp "$pkg/files/$name" "$root/$name"
done
cmp package/network/services/rm2100-bndstrg/files/rm2100-bndstrg.init "$root/etc/init.d/rm2100-bndstrg"
cmp package/network/config/netifd/files/lib/netifd/utils.uc "$root/lib/netifd/utils.uc"
# 在独立目录中使用镜像内的 UCI，检查首次配置和重复执行。
ucode=(qemu-mipsel -L "$root" "$root/usr/bin/ucode" -L "$root/usr/lib/ucode/*.so")
initialize_wireless() {
	"${ucode[@]}" "$root/usr/share/rm2100/defaults.uc" "$1"
	"${ucode[@]}" "$pkg/tests/defaults.uc" "$1"
}
(
	umask 077
	mkdir "$dest/config"
	touch "$dest/config/wireless"
	initialize_wireless "$dest/config"
	cp "$dest/config/wireless" "$dest/saved"
	initialize_wireless "$dest/config"
	cmp "$dest/config/wireless" "$dest/saved"
)
bash "$pkg/tests/upgrade.sh" "$root" "$dest"
node "$pkg/tests/reload.js" "${ucode[@]}"
for name in SingleSKU.dat SingleSKU_BF.dat; do
	test -s "$root/etc_ro/Wireless/RT2860AP/$name"
done
# 清单中的内核 ABI 必须与本次构建一致，外部模块还需匹配镜像内的 vermagic。
grep -Fx "kernel - $kernel_abi" "$manifest"
modules="$root/lib/modules/$kernel_version"
vermagic=$(modinfo -F vermagic "$modules/nf_conntrack.ko")
test "${vermagic% }" = "$kernel_version SMP mod_unload MIPS32_R2 32BIT"
for name in mtkhnat mt7603e mt_wifi; do
	module="$modules/$name.ko"
	test -s "$module"
	readelf -h "$module" | grep 'Machine:.*MIPS'
	test "$(modinfo -F name "$module")" = "$name"
	test "$(modinfo -F vermagic "$module")" = "$vermagic"
	nm --undefined-only --format=just-symbols "$module" > "$dest/$name.imports"
done
test "$(<"$root/etc/modules.d/55-rm2100-hnat")" = mtkhnat
hnat="$modules/mtkhnat.ko"
cmp "$hnat" "$linux_dir"/rm2100-hnat-*/ipkg-*/kmod-rm2100-hnat/lib/modules/"$kernel_version"/mtkhnat.ko
cmp "$modules/mt7603e.ko" "$linux_dir"/rm2100-mt7603e-*/ipkg-*/kmod-rm2100-mt7603e/lib/modules/"$kernel_version"/mt7603e.ko
grep -Fx 'CONFIG_FORTIFY_SOURCE=y' "$kernel_config"
if grep -aFq 'tr_entry->CachedBuf[0]' "$modules/mt7603e.ko"; then
	echo 'MT7603 的发送模块仍含有帧头缓存越界警告' >&2
	exit 1
fi
cmp "$modules/mt_wifi.ko" "$linux_dir"/rm2100-mt7615d-*/ipkg-*/kmod-rm2100-mt7615d/lib/modules/"$kernel_version"/mt_wifi.ko
for source in flow.c rm2100.c rm2100.h updates.h; do
	cmp "package/kernel/rm2100-hnat/src/$source" "$linux_dir"/rm2100-hnat-*/"$source"
done
make -s -f package/kernel/rm2100-hnat/tests/flow.mk LINUX_VERSION="$kernel_version" test-flow
modinfo -F alias "$hnat" | grep -Fx 'of:N*T*Cmediatek,mtk-hnat_v1'
strings "$hnat" | grep -F 'EXT device missing (index=%x, func=%s), invalidating ppe entry and dropping packet'
for symbol in rm2100_hnat_register rm2100_hnat_unregister rm2100_hnat_active \
	register_switchdev_notifier unregister_switchdev_notifier queue_work_on cancel_work_sync; do
	grep -Fx "$symbol" "$dest/mtkhnat.imports"
done
modprobe --show-exports "$hnat" | cut -f2 > "$dest/mtkhnat.exports"
# 两个无线模块只依赖内核和随镜像发布的 mtkhnat 模块。
grep -F $'\tvmlinux\t' "$kernel_build/Module.symvers" | cut -f2 > "$dest/kernel.exports"
sort -u "$dest/kernel.exports" "$dest/mtkhnat.exports" > "$dest/providers"
sort -u "$dest"/*.imports > "$dest/required"
comm -23 "$dest/required" "$dest/providers" | tee "$dest/unresolved"
test ! -s "$dest/unresolved"
for name in mt7603e mt_wifi; do
	modinfo -F depends "$modules/$name.ko" | grep -E '(^|,)mtkhnat(,|$)'
done
for hook in register unregister rx tx flush; do
	for table in mtkhnat.exports mt7603e.imports mt_wifi.imports; do
		grep -Fx "rm2100_hnat_wifi_$hook" "$dest/$table"
	done
done
# 核对无线驱动、双频引导和硬件转发模块的版本。
for spec in 'rm2100-wifi - 1.0-r6' \
	'rm2100-bndstrg - 3.1.3-r1' "kmod-rm2100-hnat - $kernel_version.5.10.109-r2" \
	"kmod-rm2100-mt7603e - $kernel_version.4.1.2.0-r5" "kmod-rm2100-mt7615d - $kernel_version.5.1.0.0-r3"; do
	grep -Fx "$spec" "$manifest"
done
for name in kmod-nf-conntrack firewall4; do
	grep "^$name - " "$manifest"
done
if grep -E '^(kmod-mt76|wpad|hostapd|wpa-supplicant)' "$manifest"; then
	exit 1
fi
# 使用绝对路径，让镜像中的 UCI 只读取固件自带的配置。
qemu-mipsel -L "$root" "$root/usr/bin/ucode" -L "$root/usr/lib/ucode/*.so" -luci -e '
	let c = uci.cursor();
	assert(c.load(ARGV[0] + "/etc/config/firewall"), "firewall");
	for (let key in ["flow_offloading", "flow_offloading_hw"])
		assert(c.get_first("firewall", "defaults", key) === "0", key);
' "$root"
qemu-mipsel -L "$root" "$root/usr/sbin/rm2100-wifi-status"
qemu-mipsel -L "$root" "$root/usr/sbin/rm2100-bndstrg" --version |
	grep -Fx 'BNDSTRG_DRIVER_VER=3.1.3 OID=0x950 size=80 data=8 BTM=33'
node "$pkg/tests/profile.js" "${ucode[@]}"
sha256sum "$image"
