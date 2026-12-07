#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Integrate feeds-g010sp, Linux 6.12 Falcon patches/DTS, and diffconfig into OpenWrt v25.12.6.
set -eu

if [ "$#" -lt 1 ]; then
	echo "Usage: $0 <path-to-openwrt-v25.12.6-tree>" >&2
	exit 1
fi

REPO_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OPENWRT_DIR="$(CDPATH= cd -- "$1" && pwd)"

if [ ! -f "$OPENWRT_DIR/rules.mk" ] || [ ! -d "$OPENWRT_DIR/target/linux/lantiq" ]; then
	echo "ERROR: $OPENWRT_DIR does not look like an OpenWrt source tree" >&2
	exit 1
fi

echo "[1/4] Copying openwrt-overlay into $OPENWRT_DIR..."
cp -a "$REPO_DIR/openwrt-overlay/." "$OPENWRT_DIR/"

echo "[2/4] Updating feeds.conf (linking g010sp)..."
if [ ! -f "$OPENWRT_DIR/feeds.conf" ]; then
	cp "$OPENWRT_DIR/feeds.conf.default" "$OPENWRT_DIR/feeds.conf"
fi
grep -v '^src-link g010sp ' "$OPENWRT_DIR/feeds.conf" > "$OPENWRT_DIR/feeds.conf.tmp" || true
printf 'src-link g010sp %s/feeds-g010sp\n' "$REPO_DIR" >> "$OPENWRT_DIR/feeds.conf.tmp"
mv "$OPENWRT_DIR/feeds.conf.tmp" "$OPENWRT_DIR/feeds.conf"

echo "[3/4] Updating and installing OpenWrt feeds..."
(
	cd "$OPENWRT_DIR"
	./scripts/feeds update -a
	./scripts/feeds install -a
	./scripts/feeds install -a -p g010sp
)

echo "[4/4] Seeding .config from nokia_g010sp.diffconfig..."
cp "$REPO_DIR/configs/nokia_g010sp.diffconfig" "$OPENWRT_DIR/.config"
(
	cd "$OPENWRT_DIR"
	make defconfig
)

cat <<EOF

Done. Next steps:
1. Extract your stick's proprietary Lantiq PE/TSE/GPHY firmware into $OPENWRT_DIR/local-blobs/firmware/
   (using ./scripts/extract-pe-firmware.sh <stock-rootfs-dir> $OPENWRT_DIR/local-blobs/firmware)
   OR pass G010SP_FW_DIR=/path/to/stock/lib/firmware to make.
2. Verify kernel PPS/PTP & firmware partition flags in $OPENWRT_DIR/.config, then build:
   cd $OPENWRT_DIR && make -j\$(nproc)
EOF
