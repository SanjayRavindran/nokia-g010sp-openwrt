# OpenWrt 25.12.6 for Nokia G-010S-P (Lantiq Falcon PEB98035)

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

- **Nokia G-010S-P Port & OpenWrt `25.12.6` Extensions:** Developed using **Google Antigravity (Gemini models)** working alongside the human repository maintainer (hardware bring-up, `@rea` reverse engineering of stock binaries, 2.5G HSGMII SerDes/PE `v9.90.6.1` alignment, `tx_lockout` & overcurrent hardware safety, ITU-T G.988 MEs / PM / `ME 280` metering / SWDL policy, `gpon-igmp`, `gpon-monit`, `gpon-cal`, `otop`, `gpon-sync` + PTP/PPS/SyncE, 5-tab LuCI UI, QEMU & live hardware verification).
- **Upstream `ma5671a-openwrt` Lineage:** Derived from [juanmreyesa/ma5671a-openwrt](https://github.com/juanmreyesa/ma5671a-openwrt), whose original clean-room userland (`omcid-libre`, `ltq-osal`, `gpon-identity`, `gpon-lan`, `gpon-sfp-eeprom`, `luci-app-gpon`) was written with **Anthropic Claude** (`Claude Opus 5.5` / `Sonnet 5.5`), **OpenAI Codex**, and **xAI Grok** (retained upstream AI/Clean-Room provenance).

**Review & Verification Standard:** All AI-generated or AI-assisted C code, kernel patches, shell scripts, and Lua/JS UI views were compiled with `-Wall -Wextra -Werror`, exercised via host ASan/UBSan + LuCI mock/XSS test suites, cross-compiled for `mips_24kc` (`musl`), and verified on physical Nokia G-010S-P hardware under strict laser lockout (`tx_lockout=Y`). Nevertheless, **read and audit the optical and flash-writing code before trusting it** for your specific OLT and hardware setup.

---

## Key Features

- **Unified 4-Partition Layout (`15.50 MiB` Rootfs/Kernel + Immutable `128 KiB` RO `factory`):** Designed for mainline `U-Boot v2026.10` (`64 KiB` erase sectors), preserving per-unit `goi_config` laser calibration and factory MAC/serial safely outside `mtd2: firmware` sysupgrades.
- **Zero-Blob Userland Stack:** Clean-room GPL/BSD replacements for stock closed-source binaries (`ltq-osal` for `drv_ifxos.ko`, `omcid-libre` for `omcid`, `gpon-cal` + `otop` for `ocal`, plus open-source `onu`/`gtop`/`gexdump`/`sfp_i2c`).
- **Standards-Based GPON & Carrier Features:**
  - **ITU-T G.988:** `52` Managed Entities (`ME 329` VEIP + `ME 11` PPTP + multicast + QoS), live hardware `OMCI_MT_GET_CURRENT` PM counters, configurable SWDL policy (`reject` / RAM-only `stage_ack`).
  - **RFC 2697 / 2698 / 4115 / MEF 10.3:** `ME 280` Traffic Descriptor dual-rate color-aware metering mapped into Falcon GPE meters.
  - **RFC 2236 / 3376 / 4541:** `gpon-igmp` active IPv4 IGMPv1/v2/v3 hardware multicast snooping on `lct0` (`224.0.0.0/24` bypass, fast-leave).
  - **ITU-T G.8261 / G.8262 & IEEE 1588-2008:** Kernel `CONFIG_PPS=y` + `CONFIG_PTP_1588_CLOCK=y`, `/proc/driver/onu/synce` TX-amplitude squelch control (`mode=off` default), and `/usr/sbin/gpon-sync`.
  - **2.5G HSGMII & Pure L2 Bridge:** `3.125 Gbaud` full-rate SerDes PLL (`ARB_MODE_GIG2_5`), Clause 37 ANEG with 5 s fallback, transparent VLAN bridging on `lct0`.
  - **Hardware Protection & Diagnostics:** `mod_optic` `tx_lockout=1` hardware ENPD lockout + BOSA overcurrent `rogue` kill, `gpon-monit` health daemon (`auto_reboot=0`), `gpon-cal`, `otop`, `onu`, `gtop`, `gexdump`, and custom 5-tab `luci-app-gpon`.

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
│   ├── BUILD_AND_FLASH.md                     # Clean build, local blob extraction & flash safety
│   ├── GPON_OPERATIONS.md                     # Laser safety, VEIP/PPTP OMCI, 2.5G HSGMII & tools
│   └── MICROCODE_AND_TELEMETRY.md             # Microcode inventory, eFuse/GTC telemetry & calibration fixes
├── feeds-g010sp/                              # Custom OpenWrt feed (12 packages)
├── openwrt-overlay/                           # Target DTS, config-6.12, patches-6.12, base-files
├── openwrt-patches/
│   └── 0001-lantiq-falcon-nokia-g010sp.patch  # Unified patch against OpenWrt v25.12.6
└── scripts/
    ├── apply-to-openwrt.sh                    # Integrates this repo into a clean OpenWrt v25.12.6 tree
    ├── extract-pe-firmware.sh                 # Helper to extract PE blobs from your own stock stick
    └── run-host-tests.sh                      # Runs host ASan/UBSan C tests & LuCI validation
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

See [docs/BUILD_AND_FLASH.md](docs/BUILD_AND_FLASH.md), [docs/GPON_OPERATIONS.md](docs/GPON_OPERATIONS.md), and [docs/MICROCODE_AND_TELEMETRY.md](docs/MICROCODE_AND_TELEMETRY.md) for complete build, host testing, flash-safety, microcode/telemetry, and operational instructions.
