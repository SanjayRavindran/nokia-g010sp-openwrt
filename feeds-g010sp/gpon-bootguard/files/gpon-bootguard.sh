#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Mark this boot healthy for the U-Boot boot-count guard (see gpon-bootguard.init).

sleep 45

[ -d /sys/class/net/lct0 ] || exit 0
ubus list >/dev/null 2>&1 || exit 0
which fw_printenv fw_setenv >/dev/null 2>&1 || exit 0
[ -s /etc/fw_env.config ] || exit 0

get() { fw_printenv -n "$1" 2>/dev/null; }

# Only touch flash when a value actually has to change.
[ -n "$(get bootlimit)" ] || fw_setenv bootlimit 3
[ "$(get bootcount)" = "0" ] || fw_setenv bootcount 0
[ "$(get upgrade_available)" = "1" ] || fw_setenv upgrade_available 1

logger -t gpon-bootguard "boot healthy: bootcount=0 limit=$(get bootlimit) armed=$(get upgrade_available)"
exit 0
