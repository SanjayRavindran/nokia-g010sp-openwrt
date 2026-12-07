# Nokia G-010S-P Hardware Facts (`PEB98035` / `S25FL128S`)

## Silicon & Memory
- **SoC:** Lantiq / Intel Falcon `PEB98035` (`A22`, `CHIPID 0x201b8083`, `400 MHz` MIPS 34Kc BE)
- **RAM:** `64 MiB` DDR2; `1 MiB` reserved `nomap` for VPE1 at `0x03f00000..0x03ffffff` (`vpe1_load_addr=0x83f00000 vpe1_mem=1M`)
- **Flash:** `16 MiB` `S25FL128S` SPI NOR (`64 KiB` erase sectors, `WNG008` WSON-8)
- **External EEPROM:** `24LC02B` + VPE1 SFF-8472 slave (`0x50` / `0x51`)

## Unified 4-Partition Layout
| MTD | Offset Range | Size | Mode | Label | Role |
|---|---|---:|---|---|---|
| `mtd0` | `0x000000..0x03FFFF` | `256 KiB` | RO | `u-boot` | Mainline `U-Boot v2026.10` + SRAM SPL |
| `mtd1` | `0x040000..0x05FFFF` | `128 KiB` | RW | `u-boot-env` | Redundant U-Boot env (`0x40000`/`0x50000`, `64 KiB` sect) |
| `mtd2` | `0x060000..0xFDFFFF` | `15,872 KiB` (`15.50 MiB`) | RW | `firmware` | Unified OpenWrt `kernel` + `rootfs` + `rootfs_data` |
| `mtd3` *(Linux `mtd6ro`)* | `0xFE0000..0xFFFFFF` | `128 KiB` | RO | `factory` | Per-unit factory env (`+0x00000`) & `goi_config` tarball (`+0x10000`) |

## Verified GPIO & I2C Allocation
| Global GPIO | Bank/Pin | Hardware Behavior |
|---|---|---|
| `gpio-2` | `gpio0 2` | **Shared `ASC0_TX` (SFP Pin 2) when `asc0=0`.** Keep unclaimed (`tx-fault-gpios` omitted in DTS; `tx_fault=255`). |
| `gpio-3` | `gpio0 3` | Optical `RX_LOS` input (`gpon_optic.los-gpios`, active high). |
| `gpio-32` | `gpio1 0` | Shared `mod_def` / `ASC0` pad (`io32`). |
| `gpio-34` | `gpio1 2` | SFP EEPROM WP (`out hi` by default; driven low only after valid `A2h[123..126]` unlock). |
| `gpio-37`, `gpio-38` | `gpio1 5/6` | Linux `i2c-gpio-0` (`SDA=37`, `SCL=38`, `delay-us = <5>`). |
| `gpio-39`, `gpio-40` | `gpio1 7/8` | Owned by VPE1 SFP host-cage I2C slave (`&i2c` disabled in DTS; MPS mailbox `0x9F200200`). |

## Optical & Driver Safeguards
- **`mod_optic.ko` `tx_lockout` (`1`/`Y` default):** Gates `optic_ll_fcsi_predriver_switch()` at register level (`ENPD=0`), enabling GOI init, `OPTIC_STATE_RUN`, APD voltage, temperature, 1490 nm RSSI, and DDM while laser TX stays hardware-locked OFF.
- **Overcurrent Kill:** `drv_optic_ll_mpd.c` uses `<< 11` shift threshold calculation and `drv_optic_ll_int.c` triggers `optic_ll_pll_rogue()` immediately on `PMA_INTTX_IRNCR_OV`.
- **2.5G HSGMII (`ARB_MODE_GIG2_5`):** Full-rate `3.125 Gbaud` SerDes PLL config in `drv_onu_ll_eim.c` + Clause 37 ANEG (5 s fallback).

See [docs/MICROCODE_AND_TELEMETRY.md](MICROCODE_AND_TELEMETRY.md) for the stock microcode blob inventory (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`), exposed eFuse/GTC telemetry, and `OCAL 6.5.0` `V0K_Tref` calibration findings.
