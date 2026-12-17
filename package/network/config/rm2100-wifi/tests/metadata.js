// SPDX-License-Identifier: GPL-2.0-only
'use strict';

const assert = require('node:assert/strict');
const info = require(process.argv[2]);
assert.equal(info.compat_version, '1.1');
assert.deepEqual(info.new_supported_devices, ['xiaomi,redmi-router-ac2100']);
assert.equal(info.version.target, 'ramips/mt7621');
assert.equal(info.version.board, 'xiaomi_redmi-router-ac2100');
