#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run host unit tests (ASan/UBSan C suites and LuCI JS/ucode/XSS checks) across feeds-g010sp.
set -eu

REPO_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$REPO_DIR"

echo "=== [1/6] gpon-optic-tools ==="
make -C feeds-g010sp/gpon-optic-tools/tests clean test

echo "=== [2/6] omcid-libre ==="
make -C feeds-g010sp/omcid-libre test

echo "=== [3/6] gpon-igmp ==="
make -C feeds-g010sp/gpon-igmp/tests clean test

echo "=== [4/6] gpon-monit ==="
make -C feeds-g010sp/gpon-monit/tests clean test

echo "=== [5/6] gpon-lan ==="
make -C feeds-g010sp/gpon-lan/tests clean test

echo "=== [6/6] gpon-sync (gpon-onu-drv) & luci-app-gpon ==="
if [ -f feeds-g010sp/gpon-onu-drv/tests/test_gpon_sync.c ]; then
	cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
		-Ifeeds-g010sp/gpon-onu-drv/src/src/include \
		-o /tmp/test_gpon_sync feeds-g010sp/gpon-onu-drv/tests/test_gpon_sync.c
	/tmp/test_gpon_sync
	rm -f /tmp/test_gpon_sync
fi

if command -v node >/dev/null 2>&1 || [ -x "${UCODE:-ucode}" ]; then
	sh feeds-g010sp/luci-app-gpon/tests/run.sh
else
	echo "SKIP: luci-app-gpon tests/run.sh (host ucode not installed)"
fi

echo "=== ALL HOST TESTS COMPLETED ==="
