# OpenWrt 25.12.6 for Nokia G-010S-P (Lantiq Falcon PEB98035)

> [!IMPORTANT]
> **Before flashing anything: read [`docs/FLASHING_GUIDE.md`](docs/FLASHING_GUIDE.md).** **A verified full 16 MiB backup, especially your stick's unique `goi_config` optical calibration, MAC and serials, is mandatory.** They exist only on your stick and cannot be regenerated. Installing this firmware replaces the stock bootloader, environment and both firmware banks.

Clean, open-source userland and **Linux 6.12** kernel/driver support for the **Nokia / Alcatel-Lucent G-010S-P** GPON SFP ONT stick on **OpenWrt `v25.12.6`** (`lantiq/falcon`, board `nokia,g-010s-p`), replacing proprietary stock userland binaries (`omcid`, `drv_ifxos.ko`, `ocal`, `gpon_dti_agent`) with open-source components and unified 4-partition SPI NOR support (`15.50 MiB` `firmware` + `128 KiB` read-only `factory` calibration vault).

---

## ⚠️ Disclaimers (Read Before Building or Flashing)

1. **No Warranty:** This software is provided **"AS IS"**, without warranty of any kind (express or implied), including merchantability or fitness for a particular purpose. Flashing third-party firmware onto an SFP ONT carries real risk of rendering the hardware unbootable or damaging the optical transceiver.
2. **Laser & Optical Network Safety:**
   - The BOSA transceiver contains a Class 1 laser and a sensitive Avalanche Photo Diode (APD, `-8.0 dBm` max input).
   - Wrong optical calibration (`goi_config`) or driving TX hardware without calibration/fiber can permanently destroy the laser diode or disrupt a shared passive optical network (PON / OLT upstream TDMA timeslots).
   - `mod_optic.ko` ships with **`tx_lockout=1` (`Y`) enabled by default**, blocking BOSA TX predrivers at the hardware register layer until explicitly unlocked (`gpon_optic.main.tx_lockout='0'`). Active calibration and BERT TX commands in `gpon-cal` require both `--allow-tx` and `tx_lockout=0/N`.
3. **Proprietary Microcode Not Included:** Lantiq Packet Engine and GPHY microcode (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`) is proprietary and **is NOT included in this repository**. `feeds-g010sp/gpon-pe-firmware` provides a build-time `Makefile` only for users to package firmware legally extracted from their own device for personal local use. Do **not** redistribute compiled firmware images containing proprietary microcode.
4. **ISP & Regulatory Compliance:** Connecting non-operator equipment to a carrier GPON line may violate ISP terms of service or local telecommunications regulations. You are solely responsible for compliance and configuration.
5. **Trademarks:** Nokia, Alcatel-Lucent, Lantiq, Intel, MaxLinear, OpenWrt, Linux, Huawei, ZTE, Airtel, and Sercomm are trademarks or registered trademarks of their respective owners and appear strictly to identify compatible hardware and software.

---

## 🤖 AI / LLM-Assisted Development Disclosure

Significant portions of the Nokia G-010S-P hardware port, Linux `6.12` integration, reverse engineering analysis, clean-room C11/kernel tooling, unit test suites, and documentation in this repository were developed with heavy assistance from **Large Language Models (LLMs) / AI coding agents**:

- **Nokia G-010S-P Port & OpenWrt `25.12.6` Extensions:** Developed using **Google Antigravity (Gemini models)** working alongside the human repository maintainer (hardware bring-up, `@rea` reverse engineering of stock `7.5.3` `PE v9.90.6.1` / `mod_onu 7.5.1.0` / `mod_optic 7.5.1.0` blobs, GPE table & `ME 79`/`ME 292`/`ME 171` parity, 2.5G HSGMII SerDes alignment, `tx_lockout` & overcurrent hardware safety, BOSA DSM `loss_of_lock` & OMU circular-PI wraparound fixes, `ME 280` metering, remote TCP/UDP SWDL & OMCI capture streaming, `gpon-igmp` BPF, `gpon-monit`, `gpon-cal`, `otop`, `gpon-sync` + PTP/PPS/SyncE, client-side responsive priority-ordered LuCI `Status -> Overview` with `uci-defaults` `sysupgrade` cache-busting, and live Airtel `HWTC` OLT production verification).
- **Upstream `ma5671a-openwrt` Lineage:** Derived from [juanmreyesa/ma5671a-openwrt](https://github.com/juanmreyesa/ma5671a-openwrt), whose original clean-room userland (`omcid-libre`, `ltq-osal`, `gpon-identity`, `gpon-lan`, `gpon-sfp-eeprom`, `luci-app-gpon`) was written with **Anthropic Claude** (`Claude Opus 5.5` / `Sonnet 5.5`), **OpenAI Codex**, and **xAI Grok** (retained upstream AI/Clean-Room provenance).

**Review & Verification Standard:** All AI-generated or AI-assisted C code, kernel patches, shell scripts, and JS UI views were compiled with `-Wall -Wextra -Werror`, exercised via host ASan/UBSan + LuCI mock/XSS/real-DOM test suites, cross-compiled for `mips_24kc` (`musl`), and verified live on physical Nokia G-010S-P hardware against a production Airtel Huawei (`HWTC`) OLT (`O5`, `2500M` HSGMII, IPv4 PPPoE + IPv6 PD + VoIP VLAN 660, zero OMCI rejections). Nevertheless, **read and audit the optical and flash-writing code before trusting it** for your specific OLT and hardware setup.

---

## Key Features

- **Unified 4-Partition Layout (`15.50 MiB` Rootfs/Kernel + Immutable `128 KiB` RO `factory`):** Designed for mainline `U-Boot v2026.10` (`64 KiB` erase sectors), preserving per-unit `goi_config` laser calibration and factory MAC/serial safely outside `mtd2: firmware` sysupgrades.
- **Zero-Blob Userland Stack:** Clean-room GPL/BSD replacements for stock closed-source binaries (`ltq-osal` for `drv_ifxos.ko`, `omcid-libre` for `omcid`, `gpon-cal` + `otop` for `ocal`, plus open-source `onu`/`gtop`/`gexdump`/`sfp_i2c`).
- **Standards-Based GPON & Carrier Features (Stock `7.5.3` `PE v9.90.6.1` Parity):**
  - **ITU-T G.988 (`omcid-libre`):** `58` Managed Entities (including `ME 329` VEIP, `ME 11` PPTP, `ME 79` auto-lifecycle with `ME 47`, `ME 292` Dot1X PM, multicast, QoS), exact Stock `7.5.3` `PE v9.90.6.1` GPE table parity (`DS_GEM`, 64-bit `US_GEM`, `BRIDGE_PORT` Word 3, `LAN_PORT` 256-bit, `TAGG`, `VLAN_TREATMENT` `43 0`), live hardware `OMCI_MT_GET_CURRENT` PM counters, and `SWDL` policies (`reject`, local `/tmp` `stage_ack`, and zero-RAM `--swdl-remote <ip:port>` TCP firmware streaming + UDP OMCI mutation capture to an upstream router like VyOS).
  - **RFC 2697 / 2698 / 4115 / MEF 10.3:** `ME 280` Traffic Descriptor dual-rate color-aware metering mapped into Falcon GPE meters.
  - **RFC 2236 / 3376 / 4541:** `gpon-igmp` active IPv4 IGMPv1/v2/v3 hardware multicast snooping on `lct0` (`224.0.0.0/24` bypass, `START=70`, FID lookup, 17-insn BPF, fast-leave).
  - **ITU-T G.8261 / G.8262 & IEEE 1588-2008:** Kernel `CONFIG_PPS=y` + `CONFIG_PTP_1588_CLOCK=y`, `/proc/driver/onu/synce` TX-amplitude squelch control (`mode=off` default), and `/usr/sbin/gpon-sync`.
  - **2.5G HSGMII, Clean Boot Sequencing & Pure L2 Bridge:** `3.125 Gbaud` full-rate SerDes PLL (`ARB_MODE_GIG2_5`), Stock `LAN_PHY_STATUS_2500_UP=5`, `aging_time=300s`, `max_frame=2000`, transparent VLAN bridging on `lct0`, and boot-order synchronization (`S61gpon-lan` waits for `/proc/driver/onu/gpe_redir`, kernel `drv_onu_lan.c` gates PE packet mode on `ctrl->init` after `DISPATCHER` enable, and `/var/run/gpon-lan/ready` signals `omcid-libre --wait-lan` before `line_enable`) so `2500M` HSGMII and `LOCALMAC` come up cleanly prior to PON ranging. Lean `125`-package userspace (adds `gpon-bootguard` 3-strike U-Boot boot-guard cleaner; `6,029,581` B sysupgrade image; DHCP/DNS/PPP omitted while preserving `CONFIG_IPV6=y` + `firewall4`).
  - **Hardware Protection & Consolidated LuCI Dashboard:** `mod_optic` `tx_lockout=1` hardware ENPD lockout + live BOSA DSM `loss_of_lock` comparator (`optic_ll_rx_bosa_lol_get`) + circular 6-bit OMU PI wraparound fix (`optic_ll_rx_lol_get`) + `calibrate.stable[]`/`table_read[]`/`dac_lock` fixes + overcurrent `rogue` kill; `gpon-monit` (`auto_reboot=0`); `gpon-cal`, `otop`, `onu`, `gtop`, `gexdump`; and a **client-side responsive, priority-ordered LuCI `Status -> Overview` dashboard** (`05_gpon.js` + `luci.gpon` `read_host_overview` + `99-luci-gpon-cache-bust` `uci-defaults` hook + 4 `GPON` config tabs, 100% locally hosted with zero external web assets, Material-style compact Host Overview cards (`05_gpon.js` + `luci.gpon` TTL memoization + hidden-tab idle) with `Stock Blocks` toggle, colour-zone sensor/traffic/error indicators, info popovers, and automatic poll suppression of redundant stock panels, separated packet-loss vs line BIP-8/HEC KPI math, instant client-side metric search, collapsible sections, and deep microcode/BOSA/FSQM telemetry).

---

## Repository Structure

```text
openwrt-nokia-g010sp/
├── README.md                                  # Overview, disclaimers, AI disclosure, quick start
├── LICENSE                                    # GNU GPL v2.0 text
├── NOTICE.md                                  # Per-package licensing & proprietary exclusion notice
├── CREDITS.md                                 # Upstream, community, and AI attributions
├── configs/
│   └── nokia_g010sp.diffconfig                # OpenWrt 25.12.6 seed diffconfig
├── docs/
│   ├── HARDWARE.md                            # Silicon, GPIO/I2C/VPE1 pinmap & MMIO facts
│   ├── FLASHING_GUIDE.md                      # Fool-proof backup + stock-to-OpenWrt flashing guide
│   ├── BUILD_AND_FLASH.md                     # Clean build, local blob extraction & flash safety
│   ├── GPON_OPERATIONS.md                     # Laser safety, VEIP/PPTP OMCI, 2.5G HSGMII & tools
│   ├── ISP_SETUP_AND_VOIP.md                  # Dual-VLAN PPPoE + IMS VoIP router recipes & capture guide
│   ├── LIVE_STATUS_AND_TESTS.md               # Host/LuCI test matrix & verified live FTTH production telemetry
│   └── MICROCODE_AND_TELEMETRY.md             # Microcode inventory, Stock 7.5.3 parity, eFuse/GTC & calibration fixes
├── feeds-g010sp/                              # Custom OpenWrt feed (12 packages)
├── openwrt-overlay/                           # Target DTS, config-6.12, patches-6.12, base-files
├── openwrt-patches/
│   └── 0001-lantiq-falcon-nokia-g010sp.patch  # Unified patch against OpenWrt v25.12.6
└── scripts/
    ├── apply-to-openwrt.sh                    # Integrates this repo into a clean OpenWrt v25.12.6 tree
    ├── extract-pe-firmware.sh                 # Helper to extract PE blobs from your own stock stick
    ├── run-host-tests.sh                      # Runs host ASan/UBSan C tests & LuCI validation
    └── isp-capture/                           # Optional upstream router TCP SWDL & UDP OMCI capture daemon/CLI
```

---

## Quick Start

> **Companion Bootloader Repository:** The 4-partition unified layout (`15.50 MiB` `firmware` + `128 KiB` RO `factory` at `0xFE0000`) pairs with [SanjayRavindran/nokia-g010sp-uboot](https://github.com/SanjayRavindran/nokia-g010sp-uboot) (`U-Boot v2026.10` + SRAM SPL + BootROM UART recovery tools).

1. Clone OpenWrt **`v25.12.6`** (`https://github.com/openwrt/openwrt.git`, tag `v25.12.6`).
2. Extract your own stick's proprietary Lantiq microcode (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`) using `./scripts/extract-pe-firmware.sh <stock-rootfs-dir> <openwrt-dir>/local-blobs/firmware`.
3. Apply patches, overlay, feed, and diffconfig:
   ```sh
   ./scripts/apply-to-openwrt.sh /path/to/openwrt-25.12.6
   ```
4. Build inside `/path/to/openwrt-25.12.6`:
   ```sh
   make defconfig
   make -j$(nproc)
   ```

See [docs/BUILD_AND_FLASH.md](docs/BUILD_AND_FLASH.md), [docs/GPON_OPERATIONS.md](docs/GPON_OPERATIONS.md), [docs/ISP_SETUP_AND_VOIP.md](docs/ISP_SETUP_AND_VOIP.md), [docs/LIVE_STATUS_AND_TESTS.md](docs/LIVE_STATUS_AND_TESTS.md), and [docs/MICROCODE_AND_TELEMETRY.md](docs/MICROCODE_AND_TELEMETRY.md) for complete build, host testing, ISP/VoIP router setup, live verification status, microcode/telemetry, and operational instructions.
