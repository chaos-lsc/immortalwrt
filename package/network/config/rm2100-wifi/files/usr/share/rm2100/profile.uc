'use strict';

import { stdin } from 'fs';

// netifd 已移除停用的接口。使用具名字段，避免将 SSID 和密码拼接成分隔列表。
let request = json(stdin.read('all'));
let radio = request.config;
let five = radio.band == '5g';
let channel = int(radio.channel);
let width = radio.htmode;
let country = radio.country;
let steering = !!radio.bandsteering;
let aps = [], uplinks = [];

assert(radio.band == '2g' || five, 'Invalid band');
assert(length(country) == 2 && match(country, /^[A-Z]{2}$/), 'Set the two-letter country code');
assert('' + channel == '' + radio.channel, 'Invalid channel number');
assert(index(five ? ['VHT20', 'VHT40', 'VHT80'] : ['HT20', 'HT40'], width) >= 0,
       'Unsupported channel width');
let max2g = (country == 'US' || country == 'CA') ? 11 : 13;
let upper = channel >= 149;
if (five) {
	assert(index([36, 40, 44, 48, 149, 153, 157, 161, 165], channel) >= 0,
	       'Select a non-DFS channel');
	assert(!upper || index(['CN', 'US', 'CA', 'TW'], country) >= 0,
	       'Upper channel group unavailable for this region');
	assert(channel != 165 || width == 'VHT20', 'Channel 165 requires 20 MHz');
}
else
	assert(channel >= 1 && channel <= max2g, 'Invalid 2.4 GHz channel');

function valid_text(s, min, max) {
	return type(s) == 'string' && length(s) >= min && length(s) <= max &&
	       index(s, '\x00') < 0 && !match(s, /[[:cntrl:]]/);
}

for (let id, vif in request.interfaces) {
	let cfg = vif.config;
	assert(!length(vif.vlans) && !length(vif.stas), 'Per-station settings and dynamic VLANs are unsupported');
	assert(cfg.mode == 'ap' || cfg.mode == 'sta', 'Unsupported operating mode');
	if (steering && cfg.mode == 'ap' && length(aps) == 0)
		assert(vif.name == 'rm2100_ap' + radio.band, 'Steering requires the main access point first');
	assert(valid_text(cfg.ssid, 1, 32), 'SSID must contain 1 to 32 bytes');
	assert(cfg.encryption == 'psk2' || cfg.encryption == 'none', 'Select WPA2-PSK or open');
	if (cfg.encryption == 'psk2')
		assert(valid_text(cfg.key, 8, 63) || (valid_text(cfg.key, 64, 64) &&
		       match(cfg.key, /^[a-fA-F0-9]{64}$/)), 'Invalid WPA2 key');
	let pmf = int(cfg.ieee80211w || 0);
	assert(pmf >= 0 && pmf <= 2 && (!pmf || cfg.encryption == 'psk2'), 'Invalid PMF mode');
	assert(cfg.mode != 'sta' || !pmf, 'Station PMF configuration is unsupported');
	push(cfg.mode == 'ap' ? aps : uplinks, cfg);
}
assert(length(aps) >= 1 && length(aps) <= 8, 'Choose one to eight access points');
assert(length(uplinks) <= 1, 'Only one station interface per radio is supported');

let eachAP = join(';', map(aps, () => 1));
let htEnabled = five ? eachAP : 1;
let settings = {
	CountryCode: country, CountryRegion: max2g == 11 ? 0 : 1,
	Channel: channel, AutoChannelSelect: 0, WirelessMode: five ? 14 : 9,
	BssidNum: length(aps), E2pAccessMode: 2, WscConfMode: 0,
	BeaconPeriod: 100, DtimPeriod: 1, HT_AutoBA: 1, HT_BAWinSize: 64,
	HT_MCS: join(';', map(aps, () => 33)),
	HT_GI: htEnabled, HT_STBC: htEnabled, HT_LDPC: htEnabled, HT_AMSDU: htEnabled,
	HT_RxStream: five ? 4 : 2, HT_TxStream: five ? 4 : 2,
	HT_BW: width == 'HT20' || width == 'VHT20' ? 0 : 1,
	HT_EXTCHA: five ? ((channel - (upper ? 149 : 36)) % 8 == 0 ? 1 : 0) : (channel <= 7 ? 1 : 0),
	HT_BSSCoexistence: five ? 0 : 1, IEEE80211H: five ? 1 : 0,
	BandSteering: steering ? 1 : 0,
	BndStrgBssIdx: join(';', map(aps, (a, i) => steering && i == 0 ? 1 : 0)),
	WmmCapable: eachAP,
	AuthMode: join(';', map(aps, a => a.encryption == 'psk2' ? 'WPA2PSK' : 'OPEN')),
	EncrypType: join(';', map(aps, a => a.encryption == 'psk2' ? 'AES' : 'NONE')),
	PMFMFPC: join(';', map(aps, a => int(a.ieee80211w) > 0 ? 1 : 0)),
	PMFMFPR: join(';', map(aps, a => int(a.ieee80211w) == 2 ? 1 : 0)),
	HideSSID: join(';', map(aps, a => a.hidden ? 1 : 0)),
	NoForwarding: join(';', map(aps, a => a.isolate ? 1 : 0)),
	RRMEnable: join(';', map(aps, (a, i) => a.ieee80211k || (steering && !i) ? 1 : 0)),
	WNMEnable: join(';', map(aps, (a, i) => a.bss_transition || (steering && !i) ? 1 : 0)),
	ApCliEnable: length(uplinks)
};
if (five) {
	settings.NoForwardingMBCast = settings.NoForwarding;
	settings.CountryRegionABand = upper ? 4 : 6;
	settings.VHT_BW = width == 'VHT80' ? 1 : 0;
	settings.VHT_SGI = eachAP;
	settings.VHT_LDPC = eachAP;
	settings.VHT_STBC = eachAP;
}
for (let i, ap in aps) {
	settings['SSID' + (i + 1)] = ap.ssid;
	if (ap.encryption == 'psk2')
		settings['WPAPSK' + (i + 1)] = ap.key;
}
if (length(uplinks)) {
	let sta = uplinks[0];
	assert(!match(sta.ssid, /;/) && !match(sta.key || '', /;/), 'Unsupported station delimiter');
	settings.ApCliSsid = sta.ssid;
	settings.ApCliAuthMode = sta.encryption == 'psk2' ? 'WPA2PSK' : 'OPEN';
	settings.ApCliEncrypType = sta.encryption == 'psk2' ? 'AES' : 'NONE';
	if (sta.encryption == 'psk2')
		settings.ApCliWPAPSK = sta.key;
}
print('Default\n');
for (let name, value in settings)
	printf('%s=%s\n', name, value);
