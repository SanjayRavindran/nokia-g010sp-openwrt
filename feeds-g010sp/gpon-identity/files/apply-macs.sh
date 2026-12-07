#!/bin/sh
# Push mac_host / mac_lct into netifd `device` sections, only when those UCI
# options are set (the binary already rejects non-unicast / zero MACs).
# Factory MACs stay out of /etc/config/network. See CONSUMERS.md.
#
#  lct0 : `device` section with name=lct0 (created here as gpon_identity_lct0
#         if missing, so it works at first boot whatever the order of the
#         uci-defaults). network.lct keeps `device lct0`: no bridge, no rename.
#  host : every `device` section named `host` or an 8021q section whose
#         ifname is `host` (gpon-voice's gpon_voice_device = host.111, the
#         MAC the carrier's DHCP sees). Created by gpon-voice; its uci-defaults
#         calls this script again at the end.
#
# netifd reads macaddr when the device is (re)configured: first boot is fine
# (S09/S10 run before netifd S20); at runtime it takes effect at the next
# ifup of the device, never an automatic restart from here (lct0 carries the
# management/PPPoE path).

PROG=/usr/sbin/gpon-identity
[ -x "$PROG" ] || exit 0

lines=$("$PROG" --mac-lines) || exit 0
host=$(printf '%s\n' "$lines" | sed -n 's/^host=//p' | head -n 1)
lct=$(printf '%s\n' "$lines" | sed -n 's/^lct0=//p' | head -n 1)
changed=0

# defense in depth: unicast, not zero
mac_ok() {
	case "$1" in
	''|00:00:00:00:00:00) return 1 ;;
	[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]) ;;
	*) return 1 ;;
	esac
	[ $(( 0x${1%%:*} & 1 )) -eq 0 ]
}

# device sections whose name (or, with $2=vlan, 8021q ifname) matches
find_devs() {
	for s in $(uci show network 2>/dev/null | sed -n 's/^network\.\([A-Za-z0-9_]*\)=device$/\1/p'); do
		[ "$(uci -q get "network.${s}.name")" = "$1" ] && { echo "$s"; continue; }
		if [ -n "$2" ] && [ "$(uci -q get "network.${s}.type")" = 8021q ] &&
		   [ "$(uci -q get "network.${s}.ifname")" = "$1" ]; then
			echo "$s"
		fi
	done
}

apply_one() {
	sec="$1"
	mac="$2"
	cur=$(uci -q get "network.${sec}.macaddr" || true)
	managed=$(uci -q get "network.${sec}._gpon_identity_macaddr" || true)
	if [ -z "$mac" ]; then
		[ -n "$managed" ] || return 0
		if [ "$sec" = gpon_identity_lct0 ]; then
			uci -q delete "network.${sec}" || return 1
		else
			[ "$cur" != "$managed" ] || uci -q delete "network.${sec}.macaddr" || return 1
			uci -q delete "network.${sec}._gpon_identity_macaddr" || return 1
		fi
		changed=1
		return 0
	fi
	if [ "$cur" != "$mac" ]; then
		uci set "network.${sec}.macaddr=$mac" || return 1
		changed=1
	fi
	if [ "$managed" != "$mac" ]; then
		uci set "network.${sec}._gpon_identity_macaddr=$mac" || return 1
		changed=1
	fi
	return 0
}

[ -z "$host" ] || mac_ok "$host" || host=
[ -z "$lct" ] || mac_ok "$lct" || lct=

# --- host ---
secs=$(find_devs host vlan)
if [ -n "$secs" ]; then
	for s in $secs; do apply_one "$s" "$host" || true; done
elif [ -n "$host" ]; then
	logger -t gpon-identity "mac_host set but no host/host.111 device section yet (gpon-voice creates it)" 2>/dev/null || true
fi

# --- lct0 ---
secs=$(find_devs lct0 '')
if [ -z "$secs" ] && [ -n "$lct" ]; then
	uci set network.gpon_identity_lct0=device &&
	uci set network.gpon_identity_lct0.name=lct0 && secs=gpon_identity_lct0
fi
[ -n "$secs" ] || [ -z "$lct" ] || echo "gpon-identity: cannot create lct0 device section" >&2
for s in $secs; do apply_one "$s" "$lct" || true; done
# clearing the override also drops the section we created
[ -n "$lct" ] || ! uci -q get network.gpon_identity_lct0 >/dev/null || apply_one gpon_identity_lct0 ""

if [ "$changed" = 1 ]; then
	uci commit network
fi
exit 0
