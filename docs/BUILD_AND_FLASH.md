# Building, Testing & Safely Flashing

## 1. Prerequisites
- A standard OpenWrt build environment (Linux x86_64 host with `gcc`, `make`, `python3`, `git`, `xz`, etc.).
- A clean checkout of OpenWrt **`v25.12.6`**.
- Proprietary Lantiq PE/TSE/GPHY microcode extracted from your own stock Nokia G-010S-P unit (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`).

## 2. Extract Local Microcode Blobs (Not Included in Repo)
```sh
./scripts/extract-pe-firmware.sh /path/to/stock_rootfs /path/to/openwrt-25.12.6/local-blobs/firmware
```

## 3. Integrate & Build
```sh
./scripts/apply-to-openwrt.sh /path/to/openwrt-25.12.6
cd /path/to/openwrt-25.12.6
make -j$(nproc)
```
Output image: `bin/targets/lantiq/falcon/openwrt-lantiq-falcon-nokia_g-010s-p-squashfs-sysupgrade.bin`.

Verify image size is strictly below `15,872 KiB` (`16,252,928` bytes, typically `~6.3 MiB`) so it never overflows `mtd2` toward `mtd3: factory`.

## 4. Host Unit Tests
```sh
./scripts/run-host-tests.sh
```
Runs ASan/UBSan tests across `gpon-optic-tools`, `omcid-libre`, `gpon-igmp`, `gpon-monit`, `gpon-lan`, `gpon-sync`, and `luci-app-gpon` (tests requiring host `ucode` or trace dumps skip cleanly if absent).

## 5. Safe `sysupgrade` Checklists
If upgrading an already-converted 4-partition stick (`U-Boot v2026.10`) without UART attached (e.g., over a 2.5G media converter):
1. Verify current UCI state before flashing:
   ```sh
   uci get gpon_optic.main.tx_lockout    # keep '1' without fiber
   uci get gpon_lan.main.speed           # '2500' for 2.5G HSGMII, '1000' for 1G
   uci get network.lan.device            # 'lct0'
   ```
2. Verify image SHA-256 and `sysupgrade -T /tmp/sysupgrade.bin` exits `0`.
3. Run `sysupgrade /tmp/sysupgrade.bin` (**do NOT pass `-n`** unless UART recovery is connected, because `-n` wipes `network` and `gpon_lan.main.speed`).
4. Wait ~115 seconds for SPI NOR write, reboot, and SGMII/HSGMII link training.
