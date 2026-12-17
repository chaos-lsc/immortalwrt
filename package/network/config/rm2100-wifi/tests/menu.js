// SPDX-License-Identifier: GPL-2.0-only
'use strict';

const assert = require('node:assert/strict');
const { readdirSync, existsSync } = require('node:fs');
const { resolve } = require('node:path');

const root = resolve(process.argv[2]);
const menus = resolve(root, 'usr/share/luci/menu.d');
const route = 'admin/network/wireless';
const owners = [];
for (const file of readdirSync(menus).filter(name => name.endsWith('.json'))) {
	const menu = require(resolve(menus, file));
	assert(!menu['admin/network/rm2100'], file);
	if (menu[route]) owners.push(file);
}
assert.deepEqual(owners, ['luci-mod-network.json']);
const wireless = require(resolve(menus, owners[0]))[route];
assert.equal(wireless.title, 'Wireless');
assert.deepEqual(wireless.action, { type: 'view', path: 'network/wireless' });
assert(!existsSync(resolve(root, 'www/luci-static/resources/view/network/rm2100.js')));

const acl = resolve(root, 'usr/share/rpcd/acl.d');
const group = 'luci-mod-network-config';
assert(wireless.depends.acl.includes(group));
const network = require(resolve(acl, 'luci-mod-network.json'))[group];
const status = require(resolve(acl, 'rm2100-wifi.json'))[group].read;
assert(network.read.uci.includes('wireless') && network.write.uci.includes('wireless'));
assert(network.read.ubus.file.includes('exec') && status.ubus.file.includes('read'));
assert(status.file['/usr/sbin/rm2100-wifi-status'].includes('exec'));
assert(status.file['/var/run/rm2100/bndstrg.json'].includes('read'));
assert(status.file['/tmp/run/rm2100/bndstrg.json'].includes('read'));
assert(status.ubus.service.includes('list') && status.ubus.system.includes('info'));
