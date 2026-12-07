#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copy Lantiq proprietary PE/TSE/GPHY microcode blobs from a user's stock Nokia G-010S-P rootfs
# into local-blobs/firmware for local openwrt-nokia-g010sp builds. Do not redistribute.
set -eu

if [ "$#" -lt 2 ]; then
	echo "Usage: $0 <extracted-stock-rootfs-dir-or-lib-firmware> <dest-firmware-dir>" >&2
	exit 1
fi

SRC="$1"
DST="$2"

if [ -d "$SRC/lib/firmware/sfu" ]; then
	FW_ROOT="$SRC/lib/firmware"
elif [ -d "$SRC/sfu" ]; then
	FW_ROOT="$SRC"
else
	echo "ERROR: could not find sfu/ under $SRC" >&2
	exit 1
fi

mkdir -p "$DST/sfu"
for f in falcon_gpe_fw.bin tse0.bin tse1.bin tse2.bin tse3.bin tse4.bin tse5.bin; do
	test -f "$FW_ROOT/sfu/$f" || { echo "ERROR: missing $FW_ROOT/sfu/$f" >&2; exit 1; }
	cp "$FW_ROOT/sfu/$f" "$DST/sfu/$f"
done

test -f "$FW_ROOT/phy11g.bin" || { echo "ERROR: missing $FW_ROOT/phy11g.bin" >&2; exit 1; }
cp "$FW_ROOT/phy11g.bin" "$DST/phy11g.bin"

echo "Copied stock PE/TSE/GPHY blobs into $DST (local build use only; do not commit or redistribute)."
sha256sum "$DST/sfu/"* "$DST/phy11g.bin"
