// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import { readfile } from 'fs';
import { cursor } from 'uci';

let c = cursor(ARGV[0]);
assert(c.load(ARGV[0] + '/wireless'), 'Cannot load wireless configuration');

function blank(section, fields) {
	for (let k, v in section)
		if (substr(k, 0, 1) != '.' && fields[k] !== v)
			return false;
	return true;
}

function read_band(band, channel, htmode) {
	let device = 'rm2100_' + band;
	let name = 'rm2100_ap' + band;
	let radio = c.get_all('wireless', device) || {};
	let ap = c.get_all('wireless', name) || {};
	assert(!radio['.type'] || radio['.type'] == 'wifi-device', device);
	assert(!ap['.type'] || ap['.type'] == 'wifi-iface', name);
	let missing = blank(ap, { device, mode: 'ap' });
	let fresh = missing && blank(radio, { type: 'mtwifi', band, disabled: '1' });
	return { device, name, radio, ap, missing, fresh, band, channel, htmode };
}

let changed = false;
function configure(name, type, section, fields) {
	if (!section['.type']) {
		assert(c.set('wireless', name, type), name);
		section['.type'] = type;
	}
	for (let k, v in fields)
		if (section[k] !== v) {
			assert(c.set('wireless', name, k, v), name + '.' + k);
			section[k] = v;
			changed = true;
		}
}

let low = read_band('2g', '6', 'HT20');
let high = read_band('5g', '36', 'VHT80');
let shared = ['ssid', 'network', 'encryption', 'key', 'ieee80211w'];
// 保留其他无线配置升级时，不能自动向局域网增加开放接入点。
let fresh = low.fresh && high.fresh;
c.foreach('wireless', null, section => {
	if (index([low.device, low.name, high.device, high.name], section['.name']) < 0)
		fresh = false;
});
let defaults = { network: 'lan', ssid: 'RM2100', encryption: 'none' };
let steering = fresh ||
	(low.radio.bandsteering == '1' || high.radio.bandsteering == '1') &&
	low.radio.bandsteering !== '0' && high.radio.bandsteering !== '0';

// 仅在原配置要求双频引导时，向缺失的主网络共享已有的 WPA2 设置。
for (let b in [low, high]) {
	if (b.radio.disabled == '1' && !b.fresh || b.ap.disabled == '1')
		steering = false;
}
for (let b in [low, high]) {
	let radio = b.radio, ap = b.ap;
	let peer = b == low ? high : low;
	configure(b.device, 'wifi-device', radio, {
		type: radio.type || 'mtwifi', band: radio.band || b.band, country: radio.country || 'CN',
		channel: radio.channel || b.channel, htmode: radio.htmode || b.htmode,
		disabled: b.fresh ? '0' : (radio.disabled || '0')
	});

	let primary = { device: ap.device || b.device, mode: ap.mode || 'ap' };
	if (b.missing) {
		if (steering && !peer.missing &&
		    peer.ap.ssid && peer.ap.network && peer.ap.encryption == 'psk2' && peer.ap.key) {
			for (let field in shared)
				if (peer.ap[field] != null)
					primary[field] = peer.ap[field];
		}
		else {
			if (!fresh && !defaults.key) {
				let entropy = readfile('/dev/random', 12);
				assert(length(entropy) == 12, 'Cannot generate wireless key');
				defaults.encryption = 'psk2';
				defaults.key = hexenc(entropy);
			}
			primary = { ...primary, ...defaults };
		}
	}
	configure(b.name, 'wifi-iface', ap, primary);
	if (radio.type != 'mtwifi' || radio.band != b.band || ap.mode != 'ap' || ap.device != b.device ||
	    !ap.ssid || !ap.network || !(ap.encryption == 'none' || (ap.encryption == 'psk2' && ap.key)))
		steering = false;
}

for (let field in shared) {
	let empty = field == 'ieee80211w' ? '0' : '';
	if (sprintf('%J', low.ap[field] || empty) != sprintf('%J', high.ap[field] || empty))
		steering = false;
}
if (int(low.radio.steer_rssi || -58) <= int(high.radio.steer_rssi || -74))
	steering = false;

for (let b in [low, high]) {
	configure(b.device, 'wifi-device', b.radio, { bandsteering: steering ? '1' : '0' });
	if (!steering)
		continue;
	// netifd 按配置顺序分配接口，双频引导要求主网络使用 ra0 或 rai0。
	let first;
	c.foreach('wireless', 'wifi-iface', (vif) => {
		if (!first && vif.device == b.device && vif.mode == 'ap' && vif.disabled != '1')
			first = vif;
	});
	if (first['.name'] != b.name) {
		assert(c.reorder('wireless', b.name, first['.index']), b.name);
		changed = true;
	}
}
if (changed)
	assert(c.commit('wireless'), 'Cannot commit wireless configuration');
