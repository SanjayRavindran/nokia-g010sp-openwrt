# NOTICE: Licensing & Third-Party Material

This repository **does not have a single uniform license**. Each package and file carries its own license declared via `SPDX-License-Identifier` headers, package `LICENSE` files, and OpenWrt `PKG_LICENSE` fields in each `Makefile`. The full GNU General Public License version 2 text is provided in [LICENSE](LICENSE).

## Package & Directory License Matrix

| Path | License | Notes |
|---|---|---|
| `feeds-g010sp/ltq-osal` | **GPL-2.0-only** | Clean-room header-only OS abstraction replacing Lantiq `drv_ifxos.ko`, derived solely from GPL/BSD `gpon_onu_drv` / `gpon_optic_drv` headers and usage. |
| `feeds-g010sp/omcid-libre` | **GPL-2.0-only** | Clean-room C11 OMCI daemon (`LICENSE` included). Incorporates upstream `ma5671a-openwrt` architecture plus Nokia G-010S-P extensions (`ME 280` metering, 52 G.988 MEs, live PM ioctls, SWDL policy). |
| `feeds-g010sp/gpon-identity` | **GPL-2.0-only** | GPON identity parser and UCI/factory env mapper (`LICENSE` included). |
| `feeds-g010sp/gpon-lan` | **GPL-2.0-only** | LAN/SGMII/HSGMII bring-up daemon and configuration scripts. |
| `feeds-g010sp/gpon-igmp` | **GPL-2.0-only** | Active IPv4 IGMPv1/v2/v3 hardware multicast snooping daemon (RFC 2236 / 3376 / 4541). |
| `feeds-g010sp/gpon-monit` | **GPL-2.0-only** | Active GPON optical, thermal, SGMII, and `omcid` health monitor. |
| `feeds-g010sp/luci-app-gpon` | **GPL-2.0-only** | Custom 5-tab LuCI status, identity, SFP/DDM, PON/optics, and diagnostics interface + `gpon-status` CLI. |
| `feeds-g010sp/gpon-onu-drv` | **GPL-2.0-only OR BSD-2-Clause** | Lantiq Falcon ONU driver `v4.5.0` ported to Linux `6.12`, PE `v9.90.6.1`, `2.5G` HSGMII, SyncE ioctls, and `gpon-onu-tools` (`onu`, `gtop`, `gexdump`, `gpon-sync`). Retains original Lantiq copyright headers. |
| `feeds-g010sp/gpon-optic-drv` | **GPL-2.0-only OR BSD-2-Clause** | Lantiq Falcon optic/BOSA driver `v4.5.0` ported to Linux `6.12` (`LICENSE` included), with hardware `tx_lockout` and overcurrent protection. |
| `feeds-g010sp/gpon-optic-tools` | **GPL-2.0-only OR BSD-2-Clause** | `optic` CLI (`LICENSE` included), generic board GOI defaults, clean-room `/usr/sbin/gpon-cal` & `/usr/sbin/otop`. |
| `feeds-g010sp/gpon-sfp-eeprom` | **GPL-2.0-only OR BSD-2-Clause** | SFP `A0h`/`A2h` EEPROM driver, userspace daemon, and clean-room VPE1 firmware (`fw/`). |
| `feeds-g010sp/gpon-pe-firmware` | `Makefile`: **GPL-2.0-only**; Packaged payload: **Proprietary** | **Recipe Makefile only.** The Lantiq Packet Engine (`falcon_gpe_fw.bin`, `tse0..5.bin`) and GPHY (`phy11g.bin`) blobs are proprietary, **NOT shipped in this repo**, and must not be redistributed. |
| `openwrt-patches/`, `openwrt-overlay/` | **GPL-2.0-only** (same as Linux kernel / OpenWrt target files modified) | Kernel DTS, config, Linux `6.12` Falcon patches (`spi-falcon`, `gpio-falcon`, `pinctrl-falcon`, VPE loader), and OpenWrt `target/linux/lantiq` modifications. |
| `scripts/`, `configs/`, `docs/`, `README.md`, `NOTICE.md`, `CREDITS.md` | **GPL-2.0-only** | Integration scripts, seed diffconfig, and documentation authored for this project. |

## Excluded Material (Never Committed)

- Proprietary closed-source Lantiq binaries (`drv_ifxos.ko`, stock `omcid`, `ocal`, `gpon_dti_agent`).
- Proprietary microcode (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`) and compiled firmware `.bin`/`.apk` images.
- Per-unit hardware calibration bundles (`goi_config`, `goi_table_laser_ref.csv`, `goi_table_vapd_bd.csv`), full SPI flash dumps, unit MAC addresses, unit serial numbers, passwords, and host credentials.
