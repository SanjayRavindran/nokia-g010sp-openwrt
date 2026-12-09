# Falcon Microcode, Hidden Hardware Telemetry & Calibration Findings

This document records the reverse-engineering and hardware verification findings from stock Nokia G-010S-P (`PEB98035`) firmware blobs, `mod_optic` / `mod_onu` driver telemetry, and factory optical calibration migration (`OCAL 6.5.0` → OpenWrt `25.12.6`).

> **Scope & Privacy Notice:** Proprietary microcode binaries (`falcon_gpe_fw.bin`, `tse0..5.bin`, `phy11g.bin`) remain excluded from this repository. Descriptions below document structural headers, public table interfaces, and open-source driver integration only.

---

## 1. Stock Firmware & Microcode Blob Inventory

Inspected from a stock rootfs image (`/lib/firmware/`):

| Blob | Size | Version / Header | Role on Nokia G-010S-P |
|---|---:|---|---|
| `falcon_gpe_fw.bin` | `15,008 B` | `v9.90.6.1` (`09 5a 06 01`) | SFU Packet Engine (PE) microcode loaded across 6 PE cores (`PE[0..5]`): L2 bridge, Extended VLAN tagging, `64` TBM dual-rate meters, `256` TMU queues, `4`-lane hardware ACL, IPv4/IPv6 multicast forwarding, Ethernet OAM, and `gexdump` CPU exception trapping. |
| `tse0.bin` | `812 B` | Tool `v4.5`, FID `v3.11` | Table Search Engine: `IF_FID_LOOKUP_MC`, `IF_FID_LOOKUP_UC`, `IF_ETHFILT_SEARCH`, `IF_ACL_SEARCH_3`. |
| `tse1.bin` | `596 B` | Tool `v4.5`, FWD `v3.1` | Table Search Engine: MAC forwarding & aging (`IF_FWD_AGE`, `IF_FWD_FORWARD`, `IF_FWD_RELEARN`, `IF_FWD_ADD`, `IF_FWD_REMOVE`). |
| `tse2.bin` | `536 B` | Tool `v4.5`, TAG `v3.9` | Table Search Engine: VLAN tag filtering & ACL lane 1 (`IF_TAG_FILTER`, `IF_ACL_SEARCH_1`). |
| `tse3.bin` | `484 B` | Tool `v4.5`, TBL `v3.16` | Table Search Engine: IPv6 address reduction & hashing + ACL (`IF_IPV6_REDUCE`, `IF_IPV6HASH_SEARCH`, `IF_ACL_SEARCH`). |
| `tse4.bin` | `431 B` | Tool `v4.5`, MSF `v3.3` | Table Search Engine: Multicast / short-forwarding coprocessor. |
| `tse5.bin` | `544 B` | Tool `v4.5`, EXT `v3.8` | Table Search Engine: Extended VLAN translation & ACL (`IF_VLAN_TRANSLATE`, `IF_ACL_SEARCH`). |
| `phy11g.bin` | `49,152 B` | `PHY_1V6_11G_IP_AR10_A21_R8435_A134_T002C_6vB` | Internal 1000BASE-T copper GPHY firmware. **Unused on G-010S-P**, which connects strictly over `SGMII` / `2.5G HSGMII` Port 3. |
| `sfp_i2c_vpe.bin` *(stock)* | `4,060 B` ELF | VPE1 I2C bit-bang slave | Minimal `sfp_i2c_vpe_main` / `sfp_i2c_sda_interrupt` slave (`0x50`/`0x51`). No hidden registers or proprietary EEPROM pages. Replaced cleanly by open-source `sfp_eeprom_vpe.bin`. |

---

## 2. Exposed Hardware Telemetry (`OpenWrt 25.12.6`)

The open-source `mod_optic` and `mod_onu` drivers expose several hardware registers and PHY counters that were not wired into the original CLI/UI stack:

### 2.1 Silicon eFuses (`gpon-cal fuses [--json]`)
- Calls `FIO_CAL_FUSES_GET` on `/dev/optic0` (`struct optic_fusing`), reading the `16` factory silicon trim parameters plus `format` ID burned into the Falcon `PEB98035` eFuses:
  - **Measurement / ADC trims:** `vcal_mm20`, `vcal_mm100`, `vcal_mm400`, `rcal_mm`, `temp_mm`
  - **Bandgap & TX DAC trims:** `tbgp`, `vbgp`, `irefbgp`, `gain_dac_drive`, `gain_dac_bias`
  - **DCDC converter trims:** `offset_dcdc_ddr`, `gain_dcdc_ddr`, `offset_dcdc_core` (`int8_t`), `gain_dcdc_core`, `offset_dcdc_apd` (`int8_t`), `gain_dcdc_apd`
- Works safely while `tx_lockout=Y`.
- Also surfaced in LuCI under **GPON → Diagnostics → Silicon eFuses**.

### 2.2 GTC PHY Health, Ranging EqD & OLT PON-ID (`gpon-status --json`)
- Calls `/dev/onu0` ioctls `FIO_GTC_STATUS_GET`, `FIO_GTC_RANGING_GET`, `FIO_GTC_COUNTER_GET` (`curr = 1`), `FIO_GTC_PON_ID_GET`, and `FIO_GTC_LAST_CHANGE_TIME_GET`.
- Emits a structured `"gtc"` object in `gpon-status --json` (or `null` when `/dev/onu0` is unavailable):
  - **FEC & Framing:** `ds_fec_enable`, `us_fec_enable`, `ds_state`, `ds_sf_state`, `last_change_s`
  - **Ranging Equalization Delay:** `ranged_delay_enable`, `eqd_bits`, `eqd_ns` (`eqd_bits * 0.803755`), `preassigned_delay`, `random_delay`
  - **Error & GEM Counters (`uint64_t`):** `bip_errors`, `hec_corr`, `hec_uncorr`, `bwmap_corr`, `bwmap_uncorr`, `fec_bytes_corr`, `fec_words_corr`, `fec_words_uncorr`, `fec_words_total`, `rx_gem_frames`, `rx_gem_bytes`, `rx_gem_dropped`, `tx_gem_frames`, `tx_gem_bytes`, `omci_drop`, `allocations_total`, `allocations_lost`
  - **OLT Metadata:** `odn_class` (`"A"`, `"B"`, `"B+"`, `"C"`, `"C+"`), `reach_extender`, `olt_tx_power_raw`, `pon_id` (`14`-char hex string)
- Rendered in LuCI **GPON → Status → GTC PHY & Link Quality**.
- `/proc/driver/onu/gtc` is exposed in LuCI **GPON → Diagnostics** with automatic **`aes_dekey` redaction** in `luci.gpon` (`ucode`), masking key words with `********` while indicating `(default NIST key)` vs `(active OLT key)`.

### 2.3 `1550 nm` Video Overlay Sense ADCs
- `gpon-status --json` exposes `rssi1550_mv` and `rf1550_mv` from `FIO_GOI_EXT_STATUS_GET` (`meas_voltage_1550_rssi`, `meas_voltage_1550_rf`), displayed in LuCI **GPON → Status** when non-null.

---

## 3. Optical Calibration & Driver Fixes

### 3.1 `OCAL 6.5.0` `V0K_Tref` Migration (`+29 °C` BOSA Temperature Offset)
- **Root Cause:** Factory Nokia `mtd` `goi_config` written by `OCAL 6.5.0` uses a `1200 mV` diode reference voltage basis (`Tscal_ref` calibrated at `V0K_Tref = 1200`) and often omits the `V0K_Tref` UCI option. OpenWrt's `goi_defaults` sets `V0K_Tref = '1255'`. Applying a `1200 mV`-basis `Tscal_ref` alongside `V0K_Tref = 1255` inflates the computed BOSA temperature by approximately `+29 °C` at room/bench temperature, falsely tripping thermal alarms and skewing LUT selection (`Ibias`, `Imod`, `Vapd`).
- **Fix:** `gpon-optic-tools` (`optic_apply.c`) now detects legacy missing `V0K_Tref` (implicit `1200 mV`) when migrating toward `1255 mV` and automatically converts `Tscal_ref` using the exact `321 K` calibration pivot equation recovered from stock `mod_optic 7.5.1`:
  $$T_{\text{new}} = \frac{321 \cdot T_{\text{old}}}{321 + 55 \cdot T_{\text{old}}}$$

### 3.2 `rssi_1490_dark_ref` Fixed-Point Shift & Unsigned Underflow Guard
- `optic_control.c` now scales `rssi_1490_dark_ref` using `1 << OPTIC_FLOAT2INTSHIFT_CURRENT_FINE` (`1 << 14`, matching `meas_current_1490_rssi`) rather than `1 << 11`.
- `drv_optic_calc.c` clamps `(meas_value > dark_curr) ? (meas_value - dark_curr) : 0` so dark-fiber leakage variance cannot wrap the `uint32_t` difference to `0xffff` (erroneously reporting `rx_mw = 3.9999 mW` / `+6 dBm` on dark fiber).

### 3.3 `tx_lockout` Runtime Reload, `optic_powerlevel_get()`, and Disabled DCDC Rails
- **`gpon-optic.init`:** `reload_service()` restarts `gpon-optic` so runtime toggles of `gpon_optic.main.tx_lockout` immediately update FCSI predriver `ENPD` hardware registers without requiring a reboot.
- **`drv_optic_bosa.c`:** Fixed inverted NULL pointer guard in `optic_powerlevel_get()`.
- **`otop.c` / `gpon_cal.c`:** Internal Falcon `DCDC_CORE` and `DCDC_DDR` converters are disabled on the G-010S-P board (external buck regulators supply the SoC); disabled rails now report `0.00 V` cleanly instead of wrapping negative/open ADC readings to `127.01 V`.
- **External `3.3 V` SFP DDM Supply Note:** In open-source `mod_optic 4.5.0`, `OPTIC_MEASURE_VDD_HALF` selects the internal analog `Vdd/2` reference used for BJT die temperature compensation, **not** the external `3.3 V` SFP cage `Vcc` pin (stock `7.5.1` multiplexes the secondary PN pin `TSTRN` when `Tbosa_source=1` using `Vdd_scal=0.5`). Until stock PMA multiplexer bits are validated, SFP `A2h` `Vcc` remains safely pinned at nominal `3.30 V`.

---

## 4. Unused Falcon Hardware Capabilities (Roadmap)

The underlying Falcon `PEB98035` silicon and `falcon_gpe_fw.bin` microcode also include blocks that remain available via `mod_onu` / `mod_optic` ioctls for future work:
- **PRBS Optical/SerDes BERT:** Hardware pattern generator & error counter (`prbs7/15/23/31`) already exposed via `gpon-cal bert-start/bert-status/bert-stop` (`--allow-tx` + `tx_lockout=N`).
- **`4`-Lane Hardware ACL & `64` TBM Meters / `256` TMU Queues:** Microcode-backed packet classification, policing, and shaping beyond basic OMCI `ME 280` templates.
- **IPv6 Multicast (`MLDv1/v2`):** `tse3` supports IPv6 address reduction and hashing (`IF_IPV6_REDUCE`, `IF_IPV6HASH_SEARCH`) analogous to `gpon-igmp`.
- **Hardware Exception Capture (`gexdump`):** Packet Engine exception trapping to CPU (`PE[0..5]` → `gexdump`).
- **Ethernet OAM & SyncE / `1PPS` / ToD:** Built into GPE microcode (`mod_onu`) and partially wired via `/usr/sbin/gpon-sync` and `/proc/driver/onu/synce`.

---

## 5. Option #1 Stock `7.5.3` (`PE v9.90.6.1`) Microcode & Driver Parity + Merged LuCI Telemetry

Reverse engineering of Stock `7.5.3` (`mod_onu 7.5.1.0`, `mod_optic 7.5.1.0`, `PE v9.90.6.1`) identified and resolved every bitfield, OMCI ME, optical servo, and telemetry gap:

### 5.1 GPE Coprocessor & `mod_onu` Table Alignment
- **COP Struct Layout Alignment (`gpon-onu-drv`):** Fixed `DS_GEM_PORT`, 64-bit `US_GEM_PORT`, `BRIDGE_PORT` Word 3, `LAN_PORT` 256-bit (`q_mark=3`, `dot1_xstate=1`, `per_vlan_meter=1`, `ext_vlan_inc=1`), and `TAGG` off-by-one field offsets to match `PE v9.90.6.1`, plus `gpe_sce_constants_set` and `aging_time=300s` (`onu gpeatg`).
- **2.5G HSGMII & MTU `2000`:** Aligned `LAN_PHY_STATUS_2500_UP = 5` (`gpon-onu-drv` & `gpon-monit`) and `gpon-lan` `max_frame=2000`.
- **`FIO_GPE_SCE_VERSION_GET` Fallback (`drv_onu_gpe.c` + `gpon-status.c`):** Because `ONU_GPE_STATUS_TABLE[ONU_GPE_STATUS_VERS]` can read `0` while `ctrl->pe_fw[idx].ver` holds the loaded firmware header, `gpe_sce_version_get()` now falls back to `ctrl->pe_fw[idx].ver` (and `gpon-status` falls back to `/lib/firmware/a2x/falcon_gpe_fw.bin` bytes `0..3`), cleanly reporting **`9.90.6.1`**.

### 5.2 `mod_optic` Servo, Mutex & `loss_of_lock` Fixes
- **Calibration & Concurrency (`gpon-optic-drv`):** Restored `calibrate.stable[]`, `table_read[]`, `dac_lock` mutex protection, `goi_lts_cfg_set` bit packing, and `EXTTEMP` LUT handling.
- **Live BOSA `loss_of_lock` Re-Poll (`drv_optic_goi.c`, `drv_optic_bosa.c`, `drv_optic_ll_int.c`):** Previously, an early boot `IRQ INTRX: Loss Of Lock` stayed latched `true` after `O5` came up; GOI status queries now re-poll live `optic_ll_rx_lol_get()` so `loss_of_lock` accurately clears (`false`) in `O5`.
- **Expected Cold-Boot MPD Convergence Note:** On initial laser turn-on (`t~80–89s`), `mod_optic` commonly emits a short ~8 s burst of `[optic] bias/mod regulated out of range (100 percentage) -> reset` while dual-loop MPD servos converge to the live fiber budget; this settles automatically with all 6 BOSA alarms remaining `false`.

### 5.3 Zero-Rejection `omcid-libre` & Remote SWDL / Event Streaming
- **`ME 171` Discard Treatment Parity:** Fixed `ONU_GPE_VLAN_TREATMENT_TABLE[0]` (`43 0`) to `0008000f 8708000f` (`inner_not_generate=1`, `outer_not_generate=1`, `discard_enable=1`, `taga_tpid=4`, `tagb_tpid=4`) matching `onu gpe_extvlan_translate` (`data0=0x00000010` when translated/discarded).
- **Missing G.988 Classes (`58` total):** Added `ME 79` (auto-created/deleted alongside `ME 47`) and `ME 292` (Dot1X PM history data), eliminating all `omci rc=` rejections against live Airtel Huawei (`HWTC`) OLTs (`veip` profile required for dual Internet VLAN `100` + VoIP VLAN `660`).
- **Remote SWDL & OMCI Event Capture (`--swdl-remote <ip:port>`):** Streams `ME 7` sections over TCP (`SWDL` `S`/`W`/`E`/`A`/`C`, I.363.5 AAL5 CRC-32 verified on the receiver, zero `/tmp` RAM consumed on the stick) and emits non-blocking `MSG_NOSIGNAL` UDP `omci_event` JSON records to an upstream router (e.g. VyOS `192.168.250.1:8765`).

### 5.4 Merged `Status -> Overview` (`05_gpon.js` + Expanded `gpon-status.c`)
- Removed the separate `GPON -> Status` menu tab and merged full ONT + microcode telemetry directly into OpenWrt's native **`Status -> Overview`** (`view/status/include/05_gpon.js`).
- `gpon-status.c` adds `pe_fw_version`, `gpe_hw` (FSQM `fsqm_free`/`fsqm_llt_max`, `fsqm_irnicr`, `gpearb_cntr`, `aging_time`, `max_frame_size`, PDUs), `bridge_ports[]`, `microcode_parity`, `gtc_regs` (plus `rx_gem_bytes` fallback to `/proc/driver/onu/gtc` `gem_rxbcnt`), `bosa_hw` (`ith_ma`, `se_uw_ma`, 6x alarms, MPD calibration), and `driver_health` (`/proc/driver/{onu,optic}/status` FIFO/IRQ counters).
- `05_gpon.js` executes all responsive breakpoints (Ultrawide 2-col Bento / Desktop 4-col / Tablet 2-col / Mobile stacked), client search filtering, quick-jump pills, pause toggle, `Zero Error Baseline` deltas, and rate calculations purely in the browser (`0` extra GPON CPU load, `0` external web assets).
