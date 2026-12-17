// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import { sha256 } from 'digest';
import { stdin } from 'fs';

let request = json(stdin.read('all'));
let radio = request.config;
let five = radio.band == '5g';
let previous = request.data?.rm2100_state ? json(request.data.rm2100_state) : null;

// 只有双频引导服务读取这些参数。驱动仍需知道双频引导开关。
for (let option in ['steer_rssi', 'steer_dwell', 'steer_cooldown'])
	delete radio[option];

// 接口顺序、所属网络和网桥均参与比较。AP 编号与 profile.uc 一致。
let settings = {};
let slot = 0;
for (let id, vif in request.interfaces) {
	let cfg = vif.config;
	if (cfg.mode != 'ap')
		continue;

	let name = (five ? 'rai' : 'ra') + slot;
	let values = settings[name] = { NoForwarding: cfg.isolate ? 1 : 0 };
	delete cfg.isolate;
	if (five) {
		values.NoForwardingMBCast = values.NoForwarding;
		// MT7615D 的 RrmEnable 同时更新信标中的能力信息。
		values.RrmEnable = cfg.ieee80211k || (radio.bandsteering && slot == 0) ? 1 : 0;
		delete cfg.ieee80211k;
	}
	slot++;
}

let digest = sha256(sprintf('%J', [radio, request.interfaces]));
assert(digest, 'Cannot hash radio configuration');
let live = previous?.digest === digest;
let commands = [];
if (live) {
	for (let name, values in settings)
		for (let key, value in values)
			if (previous.settings[name][key] !== value)
				push(commands, { name, setting: key + '=' + value });
}

// netifd 将设备数据作为字符串保存，避免将无线密码传给通知命令。
printf('%J\n', { live, commands, state: sprintf('%J', { digest, settings }) });
