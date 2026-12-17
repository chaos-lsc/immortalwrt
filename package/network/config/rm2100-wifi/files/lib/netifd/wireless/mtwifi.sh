#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only

. /lib/netifd/netifd-wireless.sh
init_wireless_driver "$@"

drv_mtwifi_init_device_config() {
	config_add_string country
	config_add_boolean bandsteering
	config_add_int 'steer_rssi:integer' steer_dwell steer_cooldown
}

drv_mtwifi_init_iface_config() {
	config_add_boolean hidden isolate ieee80211k bss_transition
	config_add_int ieee80211w
}

drv_mtwifi_init_vlan_config() {
	return 0
}

drv_mtwifi_init_station_config() {
	return 0
}

drv_mtwifi_cleanup() {
	return 0
}

mtwifi_select() {
	case "$1" in
		rm2100_2g) prefix=ra; client=apcli0; slot=1; module=mt7603e ;;
		rm2100_5g) prefix=rai; client=apclii0; slot=2; module=mt_wifi ;;
		*) return 1 ;;
	esac
	main="${prefix}0"
	profile="$state/mt7615.$slot.dat"
}

mtwifi_up() {
	local mode name
	[ "$failed" = 0 ] || return 1
	json_select config
	json_get_var mode mode
	json_select ..
	case "$mode" in
		ap) name="$prefix$count"; count=$((count + 1)) ;;
		sta) name="$client" ;;
		*) failed=1; return 1 ;;
	esac
	if [ "$live" != 1 ] && ! ip link set dev "$name" up; then
		failed=1
		return 1
	fi
	# 先停用附加接口和客户端，再停用主接口。
	opened="$name $opened"
	# 在子进程中切换 JSON 命名空间，保留 ubus 命令的退出状态。
	if ! (json_set_namespace wdev && _wireless_add_vif "$1" "$name"); then
		failed=1
		return 1
	fi
}

mtwifi_close() {
	local name
	for name in $opened; do
		[ ! -d "/sys/class/net/$name" ] || ip link set dev "$name" down || return 1
	done
	# 两款驱动在首次打开主接口时根据 BssidNum 创建接入点。
	if [ -d "/sys/module/$module" ]; then
		rmmod "$module" || return 1
	fi
	rm -f "$profile" "$state/$main"
}

mtwifi_check_pair() {
	local field a b near far
	[ "$(uci -q get wireless.rm2100_2g.bandsteering)" = 1 ] &&
		[ "$(uci -q get wireless.rm2100_5g.bandsteering)" = 1 ] || return 1
	near="$(uci -q get wireless.rm2100_2g.steer_rssi)"
	far="$(uci -q get wireless.rm2100_5g.steer_rssi)"
	[ "${near:--58}" -gt "${far:--74}" ] || return 1
	for field in ssid encryption key ieee80211w network; do
		a="$(uci -q get "wireless.rm2100_ap2g.$field")"
		b="$(uci -q get "wireless.rm2100_ap5g.$field")"
		if [ "$field" = ieee80211w ]; then
			a=${a:-0}
			b=${b:-0}
		fi
		[ "$a" = "$b" ] || return 1
	done
}

mtwifi_update() {
	local JSON_PREFIX=rm2100_ changes keys key name setting active flags
	changes="$(printf '%s' "$data" | ucode /usr/share/rm2100/reload.uc)" || return 1
	json_load "$changes" || return 1
	json_get_var next state || return 1
	json_get_var live live || return 1
	if [ "$live" != 1 ] || [ ! -f "$state/$main" ]; then
		live=0
		mtwifi_stop_radio || return 1
		mv -f "$profile.new" "$profile" || return 1
		modprobe "$module" || { mtwifi_close; return 1; }
		return 0
	fi

	[ -d "/sys/module/$module" ] && [ -s "$profile" ] || return 1
	read -r active < "$state/$main" || return 1
	for name in $active; do
		read -r flags < "/sys/class/net/$name/flags" || return 1
		[ "$((flags & 1))" = 1 ] || return 1
	done

	json_select commands || return 1
	json_get_keys keys || return 1
	if [ -z "$keys" ]; then
		rm -f "$profile.new"
		return $?
	fi
	for key in $keys; do
		json_select "$key" || return 1
		json_get_var name name || return 1
		json_get_var setting setting || return 1
		iwpriv "$name" set "$setting" || return 1
		json_select ..
	done
	mv -f "$profile.new" "$profile"
}

mtwifi_setup() {
	local selected disabled ifaces bandsteering opened="" count=0 failed=0 live next
	flock -x 9 || return 1
	json_select config
	json_get_var selected band
	json_get_var disabled disabled
	json_get_var bandsteering bandsteering
	json_select ..
	[ "rm2100_$selected" = "$1" ] || return 1
	json_get_keys ifaces interfaces
	if [ "$disabled" = 1 ] || [ -z "$ifaces" ]; then
		mtwifi_stop_radio || return 1
		(json_set_namespace wdev && _wireless_set_data && _wireless_set_up)
		return $?
	fi
	if [ "$bandsteering" = 1 ]; then
		mtwifi_check_pair || return 1
	fi
	if ! printf '%s' "${data:?}" | ucode /usr/share/rm2100/profile.uc > "$profile.new"; then
		rm -f "$profile.new"
		return 1
	fi
	if ! mtwifi_update; then
		rm -f "$profile.new"
		return 1
	fi
	# netifd 每次执行 setup 都重新建立接口与网络的关联。
	for_each_interface "ap" mtwifi_up
	for_each_interface "sta" mtwifi_up
	if [ "$failed" != 0 ] || [ "$count" = 0 ]; then
		if [ "$live" = 1 ]; then
			mtwifi_stop_radio
		else
			mtwifi_close
		fi
		return 1
	fi
	if [ "$live" != 1 ] && [ "$main" = rai0 ] && ! /usr/libexec/rm2100/mt7615-irq; then
		logger -t mtwifi "无法设置 rai0 中断的 CPU 亲和性"
	fi
	if [ "$live" != 1 ] && ! printf '%s\n' "$opened" > "$state/$main"; then
		mtwifi_close
		return 1
	fi
	if [ "$bandsteering" = 1 ] && [ -f "$state/ra0" ] && [ -f "$state/rai0" ]; then
		# procd 根据命令行参数判断双频引导服务是否需要重新启动。
		if ! /etc/init.d/rm2100-bndstrg reload 9>&-; then
			mtwifi_stop_radio
			return 1
		fi
	fi
	if ! (json_set_namespace wdev && _wireless_set_data "rm2100_state=$next" && _wireless_set_up); then
		mtwifi_stop_radio
		return 1
	fi
}

drv_mtwifi_setup() {
	local state=/var/run/rm2100 prefix client slot module main profile
	umask 077
	if ! mtwifi_select "$1" || ! mkdir -p "$state" || ! mtwifi_setup "$1" 9>"$state/lock"; then
		wireless_setup_failed MTWIFI_SETUP_FAILED
		return 1
	fi
}

mtwifi_stop_radio() {
	local opened
	[ -f "$state/$main" ] || return 0
	if [ -f "$state/ra0" ] && [ -f "$state/rai0" ]; then
		/etc/init.d/rm2100-bndstrg stop 9>&-
	fi
	read -r opened < "$state/$main" || return 1
	mtwifi_close
}

mtwifi_teardown() {
	flock -x 9 || return 1
	mtwifi_stop_radio
}

drv_mtwifi_teardown() {
	local state=/var/run/rm2100 prefix client slot module main profile
	mtwifi_select "$1" || return 1
	[ -d "$state" ] || return 0
	mtwifi_teardown 9>"$state/lock"
}

add_driver mtwifi
