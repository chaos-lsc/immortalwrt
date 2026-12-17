// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import { cursor } from 'uci';

let c = cursor(ARGV[0]);
assert(c.load(ARGV[0] + '/wireless'));
for (let band in ['2g', '5g']) {
	let device = 'rm2100_' + band;
	let radio = c.get_all('wireless', device);
	let ap = c.get_all('wireless', 'rm2100_ap' + band);
	assert(radio && radio['.type'] == 'wifi-device' && radio.type == 'mtwifi', device);
	assert(radio.band == band && radio.disabled === '0', device + ' disabled');
	assert(radio.bandsteering === '1', device + ' bandsteering');
	assert(radio.country == 'CN' && radio.channel == (band == '2g' ? '6' : '36'));
	assert(radio.htmode == (band == '2g' ? 'HT20' : 'VHT80'));
	assert(ap && ap['.type'] == 'wifi-iface' && ap.device == device && ap.mode == 'ap');
	assert(ap.disabled != '1' && ap.hidden != '1' && ap.network == 'lan');
	assert(ap.ssid === 'RM2100' && ap.encryption === 'none', band + ' 开放认证');
	assert(ap.key === null && ap.ieee80211w === null, band + ' 无密码和管理帧保护');
}
