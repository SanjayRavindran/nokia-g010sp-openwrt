#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Mark this boot healthy for the U-Boot boot-count guard (see gpon-bootguard.init).

sleep "${GPON_BOOTGUARD_DELAY:-45}"

R="${GPON_BOOTGUARD_ROOT:-}"
# Never clear bootcount from a RAM-booted rescue initramfs (which lacks /rom).
[ -d "$R/rom" ] || exit 0
[ -d "$R/sys/class/net/lct0" ] || exit 0
ubus list >/dev/null 2>&1 || exit 0
command -v fw_printenv >/dev/null 2>&1 || exit 0
command -v fw_setenv >/dev/null 2>&1 || exit 0
[ -s "$R/etc/fw_env.config" ] || exit 0

env_dump=$(fw_printenv 2>&1) || {
	logger -t gpon-bootguard "skip: fw_printenv failed ($env_dump)"
	exit 0
}
if printf '%s\n' "$env_dump" | grep -qiE 'bad crc|cannot read'; then
	logger -t gpon-bootguard "skip: u-boot-env CRC/read error; refusing to overwrite"
	exit 0
fi

get_val() {
	printf '%s\n' "$env_dump" | awk -F= -v k="$1" '$1 == k { print substr($0, length(k) + 2); exit }'
}

cur_limit=$(get_val bootlimit)
cur_count=$(get_val bootcount)
cur_avail=$(get_val upgrade_available)

batch=""
[ -n "$cur_limit" ] || batch="${batch}bootlimit 3
"
[ "$cur_count" = "0" ] || batch="${batch}bootcount 0
"
[ "$cur_avail" = "1" ] || batch="${batch}upgrade_available 1
"

if [ -n "$batch" ]; then
	if ! printf '%s' "$batch" | fw_setenv -s - >/dev/null 2>&1; then
		logger -t gpon-bootguard "warn: fw_setenv batch update failed"
		exit 1
	fi
fi

logger -t gpon-bootguard "boot healthy: bootcount=0 limit=${cur_limit:-3} armed=1"
exit 0
