# Verification Test Suites & Live Production Status

This document records the automated host test results, target build verification metrics, and sanitized live production validation observed on a **Nokia G-010S-P** (`OpenWrt 25.12.6`, `Linux 6.12.112`, `2.5G HSGMII`) running behind an upstream router on a live carrier GPON (`HWTC` OLT) dual-VLAN Internet + VoIP/IMS line.

---

## 1. Host ASan / UBSan & LuCI Test Suite Results

Run via `scripts/run-host-tests.sh` (or per-package `make test`) compiled with `-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined`:

| Suite / Package | Command | Scope & Key Verified Assertions | Status |
|---|---|---|---|
| **`omcid-libre`** | `lct_reload.sh`, `swdl`, `phase1a`, `phase1b`, `phase1b_gpe`, `airtel_veip`, `g988_full` | 58 ITU-T G.988 MEs; `ME 171` `43 0` discard treatment (`0008000f 8708000f`); `ME 79` auto-lifecycle with `ME 47`; `ME 292` Dot1X PM; `ME 280` metering; `swdl` local CRC-32 + loopback TCP streaming (`S`/`W`/`E`/`A`/`C`) + `stage_ack` + UDP `omci_event` telemetry; `lct_capture` & `--swdl-remote` procd reload rules | **PASS** |
| **`luci-app-gpon`** | `sh feeds-g010sp/luci-app-gpon/tests/run.sh` | `helper ok`, `no-device ok`, `js ok` (0 external `https?://` assets, removed `admin/gpon/status`), `acl ok`, XSS checks on `05_gpon` (`343` text nodes), `identity` (`52`), `sfp` (`10` inputs), `pon` (`14` inputs incl. `swdl_remote`), `diagnostics` (`19`), real-DOM `nodeType === 1` + `[status, system.info, system.board]` array (`306` / `310` text nodes, no `[object HTMLSpanElement]`) | **`ALL LUCI TESTS OK`** |
| **`gpon-optic-tools`** | `make -C feeds-g010sp/gpon-optic-tools/tests clean test` | `OCAL 6.5.0` `321 K` `V0K_Tref` migration math, `Calibrate`/`Tables`/`GoI` bounds, `gpon-cal` / `otop` CLI guards (`--allow-tx` + `tx_lockout`) | **PASS** |
| **`gpon-igmp`** | `make -C feeds-g010sp/gpon-igmp/tests clean test` | RFC 4541 IGMPv1/v2/v3 parsing, `224.0.0.0/24` bypass, hardware FID lookup (`onu_hw_fid_lookup`), 17-insn BPF filter, fast-leave | **PASS** |
| **`gpon-monit`** | `make -C feeds-g010sp/gpon-monit/tests clean test` | Watchdog health FSM (`O1 + LOS + tx_lockout=Y -> health="ok"`), `LAN_PHY_STATUS_2500_UP=5`, optional `auto_reboot` hysteresis | **PASS** |
| **`gpon-lan` / `gpon-sfp-eeprom`** | Host unit test suites | MTU `2000` `FIO_GPE_CFG_SET`, SGMII `2500M` setup, SFF-8472 `ALCL` / `G-010S-P` EEPROM identity & live DDM updates | **PASS** |

---

## 2. Target Image Build & Flash Partition Verification

- **Build Target:** `OpenWrt 25.12.6 r33311-981c978eff`, `lantiq/falcon` (`nokia,g-010s-p`), `Linux 6.12.112` (`musl`, `PPS` + `PTP` + `SyncE`, `125` packages (including `gpon-bootguard`))
- **Output Artifact:** `openwrt-lantiq-falcon-nokia_g-010s-p-squashfs-sysupgrade.bin`
- **Verified Image Size & SHA-256:** `6,029,581` bytes (`5.8 MiB`, clean userspace without `dnsmasq`/`odhcpd`/`ppp` while keeping `CONFIG_IPV6=y` + `firewall4`), SHA-256 `a5f991b051144e633cbf706fdce2a08a73085ddad5b468e1db79c0c78a0c76e6`, well below the `15.50 MiB` (`mtd2: firmware`) ceiling, leaving immutable `128 KiB` `mtd3: factory` (`/dev/mtd6ro`) untouched.
- **Upgrade Verification:** `sysupgrade -T /tmp/fw.bin` exited `0`; upgraded via `sysupgrade /tmp/fw.bin` (without `-n`) preserving UCI configuration (`tx_lockout`, `2500M` HSGMII, `veip`, `swdl_remote`, NTP).
- **Live Boot Sequencing & Error-Free Sync:** `gpon-lan` (`S61`, waiting on `gpe_redir` + `ctrl->init`) brings up `2500M` HSGMII and `LOCALMAC` before `omcid-libre --wait-lan` enables PON ranging; post-boot GTC error counters settled at `bip_errors=0`, `hec_corr=0`, `hec_uncorr=0`, `rx_gem_dropped=0` across `30/30` consecutive 1 s polls (`loss_of_lock=false` on `30/30` polls via `optic_ll_rx_bosa_lol_get()` DSM check). Live RAM ~`13 MiB` used, listening only on `uhttpd` (`:80`), `dropbear` (`:22`), and `omcid-libre`.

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
- **Optical Budget:** `RX -18.48 dBm` (`0.0142 mW`), `TX +1.14 dBm` (`1.30 mW`), `Bias 7.29 mA`, `VAPD 40.3 V`, SoC Die `47.9 °C`, BOSA `31.9 °C`
- **Hardware Safety Flags:** `loss_of_signal=false` (`30/30` polls), `loss_of_lock=false` (`30/30` polls, BOSA DSM threshold comparator `optic_ll_rx_bosa_lol_get()`), `pll_lock_status=true` (`30/30` polls), all 6 `bosa_hw` alarms (`rx_overload`, `bias_overload`, `mod_overload`, `laser_overload`, `rogue_p0`, `rogue_p1`) = `false`, `sfp_ddm.alarm_flags="0x0000"`
- **Watchdog & Kernel Queues:** `gpon-monit` `health="ok"` (`0` faults), `nfc_fifo_lost=0`, `optic_fifo_lost=0`, `omci_ds_drop=0`, `gpon-igmp` `hw_errors=0`

### 3.3 End-to-End Router Connectivity, LuCI & Remote SWDL Capture
- **Host Link & Routing (`2.5G` Converter):** `2500M` Full Duplex HSGMII (`<0.5 ms` RTT to ONT mgmt IP), PPPoE IPv4 (`~15.4 ms`, `0%` loss), IPv6 PD `/64` (`~16.6 ms`, `0%` loss), VoIP VLAN Gateway (`~2.8 ms`, `0%` loss), IMS Proxy (`~5.4 ms`, `0%` loss).
- **LuCI `Status -> Overview` (`05_gpon.js` + `luci.gpon`):** Served locally with `HTTP/1.1 200 OK` and **`0` external `http://`/`https://` asset URLs**; displays a compact 6-row Host Overview grid (`System`, `Memory`, `Storage`, `Port Status`, `Network`, `DHCP Leases` via `host_overview` + `system.info`/`system.board`, suppressing redundant stock panels/polls with a `Stock Blocks` toggle), separated loss vs BIP/HEC KPI math, cleaned `UNI Frame Size Histogram (US / DS)`, `"model": "Nokia G-010S-P GPON SFP ONT"`, and responsive Ultrawide/Desktop/Tablet/Mobile viewports.
- **Off-Device ISP Push Capture (`--swdl-remote`):** Verified `147` live OLT OMCI mutation events + normalized provisioning diff snapshots captured over UDP/SSH, plus a `4 KiB` end-to-end synthetic `ME 7` TCP SWDL transfer from the live stick verifying exact ITU-T I.363.5 AAL5 CRC-32 (`crc_ok=true`), SHA-256 + string extraction, `Activate`/`Commit` lifecycle logging, **`0` bytes** written to `/tmp/omcid-swdl`, and SPI NOR flash untouched.


---

## 4. Recent Enhancements & Multi-Unit Verification (`125` Packages)

- **`gpon-bootguard` & U-Boot 4-Partition Rescue Hardware Verification:**
  - Verified host dry-run simulation across 4 cases (healthy flash boot atomic clear, initramfs `/rom`-absent skip, `Bad CRC` abort, timeout exit) and validated live across repeated cold resets on a second Nokia G-010S-P unit paired with mainline `U-Boot v2026.10` (`nokia_g010sp_4part_defconfig`, `bootlimit=3` -> `bootcount=0`, `upgrade_available=1`, single `gpon-bootguard` log line with no `procd` respawn loop).
- **Material `Status -> Overview` (`05_gpon.js` + `luci.gpon`) Refinement:**
  - Upgraded to Material-style compact cards, live download/upload rate + data in/out tiles (`_prevPoll` delta guard), status-coloured metrics, red error counters, persisted `i`-icon popovers, collapsed static device info section, `gpon-srow` sensor search filter (`data-filter`), hidden-tab poll idle (`tabHidden()`), and `luci.gpon` TTL memoization (`n >= e.t` monotonic guard). Verified with `luci-app-gpon/tests/run.sh` (`ALL LUCI TESTS OK`), `node --check`, and `ucode -c`.
- **GPE Dispatcher / `gpon-lan` Boot-Race Fix (`ctrl->init` + `gpe_redir` wait):**
  - Prevented `gpon-lan` (`START=61`) from entering PE `SCE_MODE_PACKET` before `omcid-libre` (`START=62`) completes `FIO_GPE_LOW_LEVEL_MODULES_ENABLE` (`DISPATCHER` activation). Confirmed `DISP.TSTAT0` (`0xbd600508`) = `0xfff`, `IQM` UNI 3 queue draining (`qf=0 qocc=0 pocc=0`), and `0%` packet loss over `1000M` SGMII as well as `2500M` HSGMII.
