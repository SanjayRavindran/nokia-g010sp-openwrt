# Credits & Attributions

This firmware tree builds upon open-source projects, reverse engineering research, and hardware documentation from the wider OpenWrt and GPON communities:

## Upstream Foundations & Codebases

- **OpenWrt Project (`v25.12.6`)** — Base embedded Linux distribution, `lantiq/falcon` target skeleton, build system, LuCI framework, and `ucode`/`rpcd`/`procd` infrastructure (`https://openwrt.org/`).
- **Linux Kernel (`6.12.112`)** — Core MIPS32r2, `MIPS_VPE_LOADER`, `spi-mem`, `pinctrl`, `gpiolib`, `PPS`, and `PTP_1588_CLOCK` subsystems.
- **Juan Manuel Reyes (`ma5671a-openwrt`)** — Clean-room GPL userland architecture and Linux `6.12` Falcon feed (`ltq-osal`, `omcid-libre`, `gpon-identity`, `gpon-lan`, `gpon-sfp-eeprom`, base `luci-app-gpon`, Falcon `6.12` kernel patches) from `https://github.com/juanmreyesa/ma5671a-openwrt`.
- **Lantiq Deutschland GmbH / Intel / MaxLinear & Osmocom GPON** — Dual BSD/GPL open-source release of the Falcon GPON ONU (`gpon_onu_drv` `v4.5.0`), optic (`gpon_optic_drv` `v4.5.0`), and `optic` tool sources (`https://gitea.osmocom.org/gpon`).
- **Das U-Boot & Falcon Bootloader Contributors** — Mainline `U-Boot v2026.10` (`https://github.com/u-boot/u-boot`) alongside earlier Falcon/Lantiq reference ports (`danielschwierzeck/u-boot-lantiq`, `minhng99/u-boot_lantiq_falcon`, `wackejohn/openwrt`) used to validate the 4-partition cold-boot layout and SGMII initialization.
- **hack-gpon Community** — Public hardware pinout and Nokia G-010S-P SFP reference notes (`https://hack-gpon.org/`).

## AI / LLM Engineering Assistance

- **Google Antigravity (Gemini models):** Assisted the repository author with Nokia G-010S-P stock binary disassembly/analysis, Linux `6.12` real-silicon fixes (`gpio-2` `ASC0_TX` hazard, `gpio-34` WP control, `pinctrl` clock ordering, PE `v9.90.6.1` GPE alignment, `2.5G` HSGMII SerDes PLL parameters), hardware `tx_lockout` & overcurrent protection, clean-room calibration/SyncE/IGMP/health tools (`gpon-cal`, `otop`, `gpon-sync`, `gpon-igmp`, `gpon-monit`), `omcid-libre` G.988 MEs/PM/metering/SWDL extensions, 5-tab LuCI views, automated tests, and technical documentation.
- **Upstream `ma5671a-openwrt` AI Contributors:** Original clean-room upstream packages credit Anthropic Claude (`Claude Opus 5.5` / `Sonnet 5.5`), OpenAI Codex, and xAI Grok per upstream `README.md`.
