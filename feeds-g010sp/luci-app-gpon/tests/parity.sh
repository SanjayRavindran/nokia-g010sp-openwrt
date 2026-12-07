#!/bin/sh
# Compares the JS validator (identity.js) with the C one (gpon-identity --json "ignored").
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
bin="${GPON_IDENTITY_BIN:-$here/../gpon-identity/tests/gpon-identity}"
[ -x "$bin" ] || { echo "SKIP parity (no gpon-identity binary)"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
printf 'ethaddr=02:00:00:00:00:10\n' > "$tmp/factory.env"
node "$here/tests/parity.js" "$here/htdocs/luci-static/resources/view/gpon/identity.js" | while IFS="	" read -r f v ok; do
	printf "gpon.identity.%s='%s'\n" "$f" "$v" > "$tmp/uci.show"
	GPON_IDENTITY_FACTORY="$tmp/factory.env" GPON_IDENTITY_UCI="$tmp/uci.show" "$bin" --json 2>/dev/null > "$tmp/o.json" || true
	c=$(python3 -c 'import json,sys; print(0 if sys.argv[1] in json.load(open(sys.argv[2]))["ignored"] else 1)' "$f" "$tmp/o.json")
	[ "$c" = "$ok" ] || { echo "MISMATCH $f '$v' js=$ok c=$c"; touch "$tmp/bad"; }
done
[ ! -e "$tmp/bad" ] && echo "validator parity ok"
