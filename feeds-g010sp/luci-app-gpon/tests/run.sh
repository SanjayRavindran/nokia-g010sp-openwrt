#!/bin/sh
# Host tests: gpon-status helper (fixtures, ASan/UBSan) + JS syntax + XSS + validator parity + ACL check.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
root="$here/.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cc -std=gnu11 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
	-DGPON_STATUS_TEST -Wall -Wextra -Werror \
	-I"$root/gpon-onu-drv/src/src/include" -I"$root/gpon-optic-drv/src/include" \
	-I"$root/ltq-osal/include" "$here/src/gpon-status.c" -o "$tmp/gs"
python3 - "$tmp/gs" "$here/tests" <<'PY'
import json, subprocess, sys
gs, d = sys.argv[1:3]
def run(f): return json.loads(subprocess.check_output([gs, '--fixture', d + '/' + f]))
a = run('fixture.txt')
assert a["onu_dev"] is True and a["optic_dev"] is True and a["ploam"] == "O5" and a["onu_id"] == 42, a
assert a["rx_mw"] == 1.0 and a["tx_mw"] == 1.854 and a["temperature_c"] == 26.9 and a["bosa_temp_c"] == 36.9, a
assert a["bias_ma"] == 2.0 and a["tx_lockout"] is False and a["tx_enable"] is True, a
b = run('fixture-down.txt')
assert b["onu_dev"] is False and b["optic_dev"] is False and b["ploam"] == "O1" and b["onu_id"] is None, b
assert b["rx_mw"] is None and b["tx_mw"] is None and b["temperature_c"] is None and b["bias_ma"] is None, b
for args in ([], ['--bogus'], ['--fixture', '/nonexistent']):
	r = subprocess.run([gs] + args, capture_output=True)
	assert r.returncode != 0, args
print('helper ok')
PY
cc -std=gnu11 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
	-I"$root/gpon-onu-drv/src/src/include" -I"$root/gpon-optic-drv/src/include" \
	-I"$root/ltq-osal/include" "$here/src/gpon-status.c" -o "$tmp/gs-real"
"$tmp/gs-real" --json | python3 -c 'import json,sys; d=json.load(sys.stdin); assert d["ploam"] is None and not d["onu_dev"], d; print("no-device ok")'
for f in "$here"/htdocs/luci-static/resources/view/gpon/*.js "$here"/htdocs/luci-static/resources/view/status/include/*.js; do
	node --check "$f" 2>/dev/null || { cp "$f" "$tmp/x.js"; node --check "$tmp/x.js"; }
done
if grep -rnE 'https?://' "$here/htdocs" >/dev/null 2>&1; then
	echo "External URL found in htdocs/" >&2
	exit 1
fi
if grep -q 'admin/gpon/status' "$here/root/usr/share/luci/menu.d/luci-app-gpon.json"; then
	echo "admin/gpon/status still present in menu.d" >&2
	exit 1
fi
echo js ok
for js in "$here"/htdocs/luci-static/resources/view/gpon/identity.js "$here"/htdocs/luci-static/resources/view/gpon/sfp.js "$here"/htdocs/luci-static/resources/view/gpon/pon.js; do
	grep -q "method: 'apply'" "$js"
	grep -q "method: 'confirm'" "$js"
	if grep -q "method: 'commit'" "$js"; then
		echo "$js calls uci.commit" >&2
		exit 1
	fi
done
python3 - "$here/root/usr/share/rpcd/acl.d/luci-app-gpon.json" <<'PY'
import json, sys
acl = json.load(open(sys.argv[1]))["luci-app-gpon"]
read = acl["read"]["ubus"]["luci.gpon"]
assert read == ["status", "identity", "sfp", "pon", "diagnostics"], read
assert "commit" not in json.dumps(acl.get("write", {})), acl["write"]
assert acl["write"]["uci"] == ["gpon", "omcid", "gpon_optic", "gpon_lan", "sfp_eeprom"], acl["write"]
print("acl ok")
PY
sh "$here/tests/parity.sh"
node "$here/tests/xss.js" "$here/htdocs/luci-static/resources/view/gpon"
echo "ALL LUCI TESTS OK"
