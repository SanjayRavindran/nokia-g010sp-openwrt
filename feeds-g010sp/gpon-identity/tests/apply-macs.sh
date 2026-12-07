#!/bin/sh
# Functional test of files/apply-macs.sh against a uci stub and the real binary.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
[ -x "$here/gpon-identity" ] || make -C "$here" gpon-identity >/dev/null
mkdir -p "$t/bin"; cp "$here/stub/uci" "$t/bin/uci"
cat > "$t/bin/logger" <<'L'
#!/bin/sh
exit 0
L
chmod +x "$t/bin/logger"
# wrapper that plays /usr/sbin/gpon-identity with fixture env/uci
cat > "$t/gi" <<G
#!/bin/sh
GPON_IDENTITY_NO_SYSLOG=1 GPON_IDENTITY_FACTORY=$here/testdata/factory.env GPON_IDENTITY_UCI="\$MACS_UCI" exec $here/gpon-identity "\$@"
G
chmod +x "$t/gi"
sed "s|^PROG=.*|PROG=$t/gi|" "$here/../files/apply-macs.sh" > "$t/apply.sh"
export UCI_DB="$t/db" PATH="$t/bin:$PATH"
cat > "$t/db" <<'D'
network.lct=interface
network.lct.device=lct0
network.gpon_voice_device=device
network.gpon_voice_device.type=8021q
network.gpon_voice_device.name=host.111
network.gpon_voice_device.ifname=host
D
run() { MACS_UCI="$t/u.show" sh "$t/apply.sh"; }
chk() { grep -qx "$1" "$t/db" || { echo "FAIL: missing $1"; cat "$t/db"; exit 1; }; }
nochk() { ! grep -qx "$1" "$t/db" || { echo "FAIL: unexpected $1"; exit 1; }; }

printf "%s\n" "gpon.identity.mac_lct='02:aa:00:00:00:10'" "gpon.identity.mac_host='02:aa:00:00:00:12'" > "$t/u.show"
run
chk network.gpon_voice_device.macaddr=02:aa:00:00:00:12
chk network.gpon_identity_lct0=device
chk network.gpon_identity_lct0.name=lct0
chk network.gpon_identity_lct0.macaddr=02:aa:00:00:00:10
chk network.lct.device=lct0          # never bridged / renamed
nochk network.lct.macaddr=02:aa:00:00:00:10
# idempotent
cp "$t/db" "$t/db.1"; rm -f "$t/db.commits"; run; cmp "$t/db" "$t/db.1"; [ ! -e "$t/db.commits" ]

# multicast / broadcast / zero overrides: nothing applied
for bad in 01:00:5e:00:00:01 ff:ff:ff:ff:ff:ff 00:00:00:00:00:00; do
	: > "$t/db.keep"; cp "$t/db.1" "$t/db"
	printf "%s\n" "gpon.identity.mac_lct='$bad'" "gpon.identity.mac_host='$bad'" > "$t/u.show"
	run
	nochk "network.gpon_identity_lct0.macaddr=$bad"
	nochk "network.gpon_voice_device.macaddr=$bad"
done
# clearing the override removes what we managed
: > "$t/u.show"; cp "$t/db.1" "$t/db"; run
nochk network.gpon_voice_device.macaddr=02:aa:00:00:00:12
! grep -q gpon_identity_lct0 "$t/db" || { echo "FAIL: lct0 section kept"; exit 1; }
echo "apply-macs ok"
