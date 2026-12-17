// SPDX-License-Identifier: GPL-2.0-only
'use strict';

const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { randomBytes } = require('node:crypto');
const { resolve } = require('node:path');

const [program, ...args] = process.argv.slice(2);
assert(program, '需要指定 ucode 命令和模块搜索路径');
args.push(resolve(__dirname, '../files/usr/share/rm2100/profile.uc'));

function run(config, vifs, expected, rejection) {
	const interfaces = Object.fromEntries(vifs.map((v, i) => [String(i + 1).padStart(2, '0'), v]));
	const result = spawnSync(program, args, {
		input: JSON.stringify({ config, interfaces }), encoding: 'utf8'
	});
	if (result.error) throw result.error;
	assert.equal(result.signal, null);
	if (rejection) {
		assert.notEqual(result.status, 0);
		assert(result.stderr.includes(rejection), result.stderr);
		assert.equal(result.stdout, '');
		return;
	}
	assert.equal(result.status, 0, result.stderr);
	assert(result.stdout.startsWith('Default\n'));
	for (const field of expected)
		assert(result.stdout.includes('\n' + field + '\n'), '驱动参数校验失败');
	return result.stdout;
}

const name = randomBytes(6).toString('hex');
const key = randomBytes(16).toString('hex');
const ap = {mode: 'ap', encryption: 'psk2', key, ssid: name};
const extra = {config: {mode: 'ap', encryption: 'none', ssid: name + '-2', hidden: true, isolate: true}};
const client = {config: {...ap, mode: 'sta', ssid: name + '-3'}};

for (const [band, channel, htmode, streams] of [
	['2g', '6', 'HT40', 2], ['5g', '36', 'VHT80', 4]
]) {
	const config = {band, channel, htmode, country: 'US'};
	const main = {name: 'rm2100_ap' + band, config: {...ap, ieee80211w: 2}};
	const open = {name: main.name, config: {mode: 'ap', ssid: 'RM2100', encryption: 'none'}};
	const profile = run({...config, country: 'CN', htmode: band === '2g' ? 'HT20' : 'VHT80', bandsteering: true},
		[open], ['SSID1=RM2100', 'AuthMode=OPEN', 'EncrypType=NONE', 'PMFMFPC=0', 'PMFMFPR=0',
			'BandSteering=1', 'BndStrgBssIdx=1', 'RRMEnable=1', 'WNMEnable=1']);
	assert(!profile.includes('WPAPSK'), '开放网络不能写入无线密码');
	run(config, [main], ['BandSteering=0', 'BndStrgBssIdx=0', 'ApCliEnable=0',
		'BssidNum=1', 'SSID1=' + name, 'WPAPSK1=' + key, 'HT_TxStream=' + streams,
		'RRMEnable=0', 'WNMEnable=0', 'Channel=' + channel, 'HT_BW=1']);
	run({...config, bandsteering: true}, [main, extra, client], [
		'BssidNum=2', 'BandSteering=1', 'BndStrgBssIdx=1;0', 'RRMEnable=1;0', 'WNMEnable=1;0',
		'HT_MCS=33;33',
		...(band === '5g' ? ['HT_GI=1;1', 'HT_AMSDU=1;1', 'VHT_SGI=1;1', 'VHT_LDPC=1;1'] : ['HT_GI=1']),
		'SSID2=' + extra.config.ssid, 'AuthMode=WPA2PSK;OPEN', 'EncrypType=AES;NONE',
		'PMFMFPC=1;0', 'PMFMFPR=1;0', 'HideSSID=0;1', 'NoForwarding=0;1',
		...(band === '5g' ? ['NoForwardingMBCast=0;1'] : []),
		'ApCliEnable=1', 'ApCliSsid=' + client.config.ssid, 'ApCliWPAPSK=' + key]);
	run(config, [main, client, client], [], 'Only one station');
	run(config, [{...main, vlans: {guest: {}}}], [], 'dynamic VLANs');
	run(config, [client], [], 'one to eight access points');
	run(config, Array(9).fill(main), [], 'one to eight access points');
	run({...config, bandsteering: true}, [extra, main], [], 'main access point first');
	run({...config, channel: channel + 'x'}, [main], [], 'Invalid channel number');
	run(config, [{config: {...ap, key: key + '\nChannel=1'}}], [], 'Invalid WPA2 key');
	run(config, [{config: {...ap, ssid: name + '\0'}}], [], 'SSID must contain');
	run(config, [{config: {...ap, ssid: '频'.repeat(11)}}], [], 'SSID must contain');
	run(config, [{config: {...ap, key: ''}}], [], 'Invalid WPA2 key');
	run({...config, country: ''}, [main], [], 'two-letter country code');
}

const upper = {country: 'US', band: '5g', channel: '165', htmode: 'VHT20'};
run(upper, [extra], ['CountryRegionABand=4', 'HT_BW=0', 'VHT_BW=0']);
run({...upper, channel: '36', htmode: 'VHT80'}, [extra], ['CountryRegionABand=6', 'VHT_BW=1']);
run({...upper, htmode: 'VHT80'}, [extra], [], 'Channel 165');
run({...upper, channel: '100'}, [extra], [], 'non-DFS');
run({...upper, country: 'DE'}, [extra], [], 'Upper channel group');
