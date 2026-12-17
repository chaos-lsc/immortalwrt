# SPDX-License-Identifier: GPL-2.0-only
# shellcheck shell=bash
set -euo pipefail
umask 077
root=$1
dest=$2
tests=$(dirname "$0")
ucode=(qemu-mipsel -L "$root" "$root/usr/bin/ucode" -L "$root/usr/lib/ucode/*.so")
for scenario in missing2g missing5g independent disabled mismatch protected legacy; do
	dir="$dest/$scenario"
	mkdir "$dir"
	cp "$dest/config/wireless" "$dir/wireless"
	"${ucode[@]}" "$tests/upgrade.uc" "$dir" "$scenario" prepare
	if [ "$scenario" = protected ]; then
		cp "$dir/wireless" "$dir/before"
	fi
	for pass in 1 2; do
		"${ucode[@]}" "$root/usr/share/rm2100/defaults.uc" "$dir"
		if [ "$pass" = 1 ]; then
			"${ucode[@]}" "$tests/upgrade.uc" "$dir" "$scenario" check
			cp "$dir/wireless" "$dir/saved"
		else
			cmp "$dir/wireless" "$dir/saved"
		fi
	done
done
cmp "$dest/protected/wireless" "$dest/protected/before"
