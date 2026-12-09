# Verification Test Suites & Live Production Status

This document records the automated host test results, target build verification metrics, and sanitized live production validation observed on a **Nokia G-010S-P** (`OpenWrt 25.12.6`, `Linux 6.12.112`, `2.5G HSGMII`) running behind an upstream router on a live carrier GPON (`HWTC` OLT) dual-VLAN Internet + VoIP/IMS line.

---

## 1. Host ASan / UBSan & LuCI Test Suite Results

Run via `scripts/run-host-tests.sh` (or per-package `make test`) compiled with `-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined`:

| Suite / Package | Command | Scope & Key Verified Assertions | Status |
|---|---|---|---|
| **`omcid-libre`** | `lct_reload.sh`, `swdl`, `phase1a`, `phase1b`, `phase1b_gpe`, `airtel_veip`, `g988_full` | 58 ITU-T G.988 MEs; `ME 171` `43 0` discard treatment (`0008000f 8708000f`); `ME 79` auto-lifecycle with `ME 47`; `ME 292` Dot1X PM; `ME 280` metering; `swdl` local CRC-32 + loopback TCP streaming (`S`/`W`/`E`/`A`/`C`) + `stage_ack` + UDP `omci_event` telemetry; `lct_capture` & `--swdl-remote` procd reload rules | **PASS** |
| **`luci-app-gpon`** | `sh feeds-g010sp/luci-app-gpon/tests/run.sh` | `helper ok`, `no-device ok`, `js ok` (0 external `https?://` assets, removed `admin/gpon/status`), `acl ok`, XSS checks on `05_gpon` (`323` text nodes), `identity` (`52`), `sfp` (`10` inputs), `pon` (`14` inputs incl. `swdl_remote`), `diagnostics` (`19`), real-DOM `nodeType === 1` (`286` text nodes, no `[object HTMLSpanElement]`) | **`ALL LUCI TESTS OK`** |
| **`gpon-optic-tools`** | `make -C feeds-g010sp/gpon-optic-tools/tests clean test` | `OCAL 6.5.0` `321 K` `V0K_Tref` migration math, `Calibrate`/`Tables`/`GoI` bounds, `gpon-cal` / `otop` CLI guards (`--allow-tx` + `tx_lockout`) | **PASS** |
| **`gpon-igmp`** | `make -C feeds-g010sp/gpon-igmp/tests clean test` | RFC 4541 IGMPv1/v2/v3 parsing, `224.0.0.0/24` bypass, hardware FID lookup (`onu_hw_fid_lookup`), 17-insn BPF filter, fast-leave | **PASS** |
| **`gpon-monit`** | `make -C feeds-g010sp/gpon-monit/tests clean test` | Watchdog health FSM (`O1 + LOS + tx_lockout=Y -> health="ok"`), `LAN_PHY_STATUS_2500_UP=5`, optional `auto_reboot` hysteresis | **PASS** |
| **`gpon-lan` / `gpon-sfp-eeprom`** | Host unit test suites | MTU `2000` `FIO_GPE_CFG_SET`, SGMII `2500M` setup, SFF-8472 `ALCL` / `G-010S-P` EEPROM identity & live DDM updates | **PASS** |

---

## 2. Target Image Build & Flash Partition Verification

- **Build Target:** `OpenWrt 25.12.6 r33311-981c978eff`, `lantiq/falcon` (`nokia,g-010s-p`), `Linux 6.12.112` (`musl`, `PPS` + `PTP` + `SyncE`)
- **Output Artifact:** `openwrt-lantiq-falcon-nokia_g-010s-p-squashfs-sysupgrade.bin`
- **Verified Image Size:** `6,291,725` bytes (`~6.00 MiB`), well below the `15.50 MiB` (`mtd2: firmware`) ceiling, leaving immutable `128 KiB` `mtd3: factory` (`/dev/mtd6ro`) untouched.
- **Upgrade Verification:** `sysupgrade -T /tmp/sysupgrade.bin` exited `0`; upgraded via `sysupgrade /tmp/sysupgrade.bin` (without `-n`) preserving UCI configuration (`tx_lockout`, `2500M` HSGMII, `veip`, `swdl_remote`).

---

## 3. Live Production Telemetry & Functionality Verification

Verified live against a production carrier GPON (`HWTC` OLT) behind an upstream 2.5G router:

### 3.1 GPON, OMCI & Stock `7.5.3` Microcode Parity
| Check / Metric | Observed Live Result | Status |
|---|---|---|
| **PLOAM State & Ranging** | `O5` (`Operation`), assigned ONU-ID, `DS FSM=3`, `SF=3`, `ranged_delay_enable=true` (`EqD ~236.3 us`) | **OK** |
| **OMCI Provisioning** | `mib_profile='veip'` (`169` MEs, `upload_done=true`, `reranges=0`, `gpe_apply=true`, `gpe_writes=37`, `gpe_blocked=0`, `gpe_degraded=false`) | **OK** |
| **OMCI Rejections (`logread`)** | `omci rc=` count = **`0`** | **0 Rejections** |
| **PE Microcode Version** | `onu gpesvg 0` -> `data="9 90 6 1"`; `ubus call luci.gpon status` -> `pe_fw_version="9.90.6.1"` (`4` active PEs) | **Stock 7.5.3 Parity** |
| **FSQM Buffer Pool & Config** | `fsqm_free=18397 / 18432` (`99.8%` free), `fsqm_irnicr=0x0`, `gpearb_cntr=0xc`, `aging_time=300s`, `max_frame_size=2000 B` | **Healthy** |
| **`LAN_PORT[3]` & `43 0` Parity** | `queue_marking_mode=3`, `dot1_xstate=1`, `per_vlan_meter=1`, `ext_vlan_inc=1`; `gpe_vlantreatment[0]` = `0;1;1;1;4; ;15;4; ;15` | **Exact Parity** |
| **GTC GEM & Error Counters** | Non-zero increasing RX/TX GEM bytes (`gem_rxbcnt` fallback active); steady-state `0` delta on BIP/HEC/BWMap/FEC/OMCI/UNI errors after sync | **Steady / Clean** |

*(Note: Small `bip_errors`/`hec_corr`/`rx_gem_dropped` counts from initial `O1->O5` laser sync freeze at `0` delta once `O5` locks. Similarly, `[optic] bias/mod regulated out of range -> reset` can appear for ~`8 s` at initial cold-boot laser turn-on while dual-loop MPD servos converge to fiber power, then clears permanently.)*

### 3.2 Optical, Thermal, Driver & Watchdog Health
- **Optical Budget:** `RX -18.24 dBm` (`0.0150 mW`), `TX +1.17 dBm` (`1.31 mW`), `Bias 7.57 mA`, `Ith 5.93 mA`, `SE 117.3 uW/mA`, `VAPD 40.38 V` (target `40.25 V`)
- **Thermals & SFF-8472 DDM:** SoC Die `49.9 °C`, BOSA `33.9 °C`, SFP `A2h` DDM `33.8 °C` / `3.30 V`, `alarm_flags="0x0000"`, `warning_flags="0x0000"`
- **Hardware Safety Flags:** `loss_of_signal=false`, `loss_of_lock=false`, `pll_lock_status=true`, all 6 `bosa_hw` alarms (`rx_overload`, `bias_overload`, `mod_overload`, `laser_overload`, `rogue_p0`, `rogue_p1`) = `false`
- **Watchdog & Kernel Queues:** `gpon-monit` `health="ok"` (`0` faults), `nfc_fifo_lost=0`, `optic_fifo_lost=0`, `omci_ds_drop=0`, `gpon-igmp` `hw_errors=0`

### 3.3 End-to-End Router Connectivity, LuCI & Remote SWDL Capture
- **Host Link & Routing (`2.5G` Converter):** `2500M` Full Duplex HSGMII (`<0.5 ms` RTT to ONT mgmt IP), PPPoE IPv4 (`~15.4 ms`, `0%` loss), IPv6 PD `/64` (`~16.6 ms`, `0%` loss), VoIP VLAN Gateway (`~2.8 ms`, `0%` loss), IMS Proxy (`~5.4 ms`, `0%` loss).
- **LuCI `Status -> Overview` (`05_gpon.js`):** Served locally with `HTTP/1.1 200 OK` and **`0` external `http://`/`https://` asset URLs**; responsive across Ultrawide/Desktop/Tablet/Mobile viewports with zero ONT CPU overhead.
- **Off-Device ISP Push Capture (`--swdl-remote`):** Verified `147` live OLT OMCI mutation events + normalized provisioning diff snapshots captured over UDP/SSH, plus a `4 KiB` end-to-end synthetic `ME 7` TCP SWDL transfer from the live stick verifying exact ITU-T I.363.5 AAL5 CRC-32 (`crc_ok=true`), SHA-256 + string extraction, `Activate`/`Commit` lifecycle logging, **`0` bytes** written to `/tmp/omcid-swdl`, and SPI NOR flash untouched.
