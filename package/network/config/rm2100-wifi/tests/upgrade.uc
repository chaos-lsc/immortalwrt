// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import { cursor } from 'uci';

let c = cursor(ARGV[0]);
assert(c.load(ARGV[0] + '/wireless'));
let scenario = ARGV[1];
let missing = scenario == 'missing2g' ? '2g' : '5g';
let kept = missing == '2g' ? '5g' : '2g';
let device = 'rm2100_' + missing, name = 'rm2100_ap' + missing;
let other = 'rm2100_' + kept, main = 'rm2100_ap' + kept;
let channel = kept == '2g' ? '11' : '44';
let password = 'Saved-password-2100';

if (scenario == 'legacy') {
	if (ARGV[2] == 'prepare') {
		for (let section in [name, device, main, other])
			assert(c.delete('wireless', section));
		assert(c.set('wireless', 'radio0', 'wifi-device'));
		assert(c.set('wireless', 'radio0', 'type', 'mac80211'));
		assert(c.set('wireless', 'home', 'wifi-iface'));
		for (let k, v in { device: 'radio0', mode: 'ap', network: 'lan', ssid: 'Home', encryption: 'psk2', key: password })
			assert(c.set('wireless', 'home', k, v));
		assert(c.commit('wireless'));
	}
	else {
		assert(c.get('wireless', 'home', 'key') === password);
		for (let id in [name, main]) {
			let ap = c.get_all('wireless', id);
			assert(ap.encryption === 'psk2' && match(ap.key, /^[0-9a-f]{24}$/));
		}
	}
	exit(0);
}

if (ARGV[2] == 'prepare') {
	assert(c.set('wireless', other, 'channel', channel));
	for (let id in [main, name]) {
		assert(c.set('wireless', id, 'encryption', 'psk2'));
		assert(c.set('wireless', id, 'key', password));
		assert(c.set('wireless', id, 'ieee80211w', '2'));
		assert(c.set('wireless', id, 'ssid', 'Home'));
	}
	if (scenario == 'mismatch')
		assert(c.set('wireless', name, 'key', password + '-5g'));
	else if (scenario != 'protected') {
		assert(c.delete('wireless', name));
		if (scenario == 'missing2g' || scenario == 'independent')
			assert(c.delete('wireless', device));
		if (scenario == 'independent')
			assert(c.set('wireless', other, 'bandsteering', '0'));
		if (scenario == 'disabled')
			assert(c.set('wireless', device, 'disabled', '1'));
		assert(c.set('wireless', 'guest', 'wifi-iface'));
		for (let k, v in { device, mode: 'ap', network: 'guest', ssid: 'Guest', encryption: 'none' })
			assert(c.set('wireless', 'guest', k, v));
	}
	assert(c.commit('wireless'));
	exit(0);
}

let radio = c.get_all('wireless', device);
let ap = c.get_all('wireless', name);
let peer = c.get_all('wireless', main);
let steering = scenario == 'missing2g' || scenario == 'missing5g' || scenario == 'protected';
assert(c.get('wireless', other, 'channel') == channel);
assert(peer.ssid == 'Home' && peer.ieee80211w == '2');
assert(peer.encryption === 'psk2' && peer.key === password);
assert(radio.band == missing && radio.type == 'mtwifi');
assert(radio.disabled === (scenario == 'disabled' ? '1' : '0'));
assert(radio.bandsteering === (steering ? '1' : '0'));
assert(c.get('wireless', other, 'bandsteering') === radio.bandsteering);
assert(ap.device == device && ap.mode == 'ap' && ap.network == 'lan');
assert(ap.encryption === 'psk2');
if (steering) {
	assert(ap.ssid == peer.ssid && ap.key == peer.key && ap.ieee80211w == '2');
	let first;
	c.foreach('wireless', 'wifi-iface', (vif) => {
		if (!first && vif.device == device)
			first = vif['.name'];
	});
	assert(first == name, '主网络需要排在附加网络之前');
}
else if (scenario == 'mismatch')
	assert(ap.ssid === 'Home' && ap.key === password + '-5g');
else
	assert(ap.ssid === 'RM2100' && match(ap.key, /^[0-9a-f]{24}$/) && ap.key !== peer.key);
if (scenario != 'mismatch' && scenario != 'protected')
	assert(c.get('wireless', 'guest', 'network') == 'guest');
