# GPON Operations, Standards & Diagnostics

## 1. Laser Lockout & Calibration (`mod_optic`, `gpon-cal`, `otop`)
- Default state: `tx_lockout=Y` (`gpon_optic.main.tx_lockout='1'`, `ENPD=0`, `bias_ma=0.00`).
- Read-only diagnostics (safe without fiber):
  ```sh
  gpon-status --json
  gpon-cal status --json
  gpon-cal self-test --json
  gpon-cal tables-dump
  gpon-cal measure --samples 3 --json
  gpon-cal bert-status --json
  gpon-cal ddm --json
  otop --batch --json
  ```
- Active TX/BERT/DAC/VAPD subcommands (`cal-init`, `mpd-*`, `rssi-*`, `bert-start`, `tx-dac`, `vapd-set`) exit `2` (`REFUSED`) unless both `--allow-tx` and `tx_lockout=0/N`.

## 2. OMCI (`omcid-libre` — ITU-T G.988, RFC 4115)
- `52` supported Managed Entities (`veip` HGU `ME 329` and `pptp` SFU `ME 11`).
- `ME 280` Traffic Descriptor (`CIR`/`PIR`/`CBS`/`PBS`/`colour_mode`) referenced by `ME 268` maps onto Falcon GPE hardware meters (`FIO_GPE_METER_*`).
- `OMCI_MT_GET_CURRENT` queries live `/dev/onu0` PM counters across PM MEs `24, 50, 51, 89, 296, 312, 321, 322, 334, 341`.
- SWDL policy (`/etc/config/omcid`): `option swdl_policy 'reject'` (safe default) or `'stage_ack'` (RAM-only virtual `ME 7` ACK without mutating SPI flash).
- Status file: `/var/run/omcid/status.json`.

## 3. Multicast, SyncE/PTP & Fault Monitoring
- **Hardware IGMP (`gpon-igmp` — RFC 2236 / 3376 / 4541):** `lct0` (`lan_port 3`, fast-leave, `224.0.0.0/24` bypass) -> `/var/run/gpon-igmp/status.json`.
- **PTP / PPS / SyncE (`gpon-sync` — ITU-T G.8261/G.8262, IEEE 1588-2008):** `CONFIG_PPS=y`, `CONFIG_PTP_1588_CLOCK=y`, `/proc/driver/onu/synce` (`mode=off` default), `gpon-sync {tod-get,synce-status,synce-set}`. `force-squelch` drops host SGMII TX amplitude and refuses without `--confirm-drop-link`.
- **Fault Monitor (`gpon-monit`):** Polls BOSA overload/TX fault, die/laser temp, VAPD voltage, SGMII carrier, GPE capability, PLOAM, and `omcid-libre` liveness -> `/var/run/gpon-monit/status.json` (`auto_reboot '0'` safe default).
- **ONU / GPE CLI (`gpon-onu-tools`):** `/usr/sbin/onu`, `/usr/sbin/gtop`, `/usr/sbin/gexdump`, `/usr/sbin/gpon-sync`.
- **LuCI (`luci-app-gpon`):** `ubus call luci.gpon {status,identity,sfp,pon,diagnostics}`.


## 4. Boot Guard & LAN Ingress Diagnostics
- **3-Strike U-Boot Boot Guard (`gpon-bootguard`):** One-shot `S99` service (`[ -d /rom ]` guard so TFTP initramfs never arms it) that waits `45 s` for `lct0` + `ubus`, aborts on `fw_printenv` `Bad CRC`, and atomically clears `bootcount=0`, `bootlimit=3`, `upgrade_available=1` via `fw_setenv -s -` independently of PON/OLT link state.
- **GPE Dispatcher / LAN Ingress Check (if `lct0` `RX == 0` while `ICTRLL` increments):**
  ```sh
  onu onurg 32 0xbd600508   # DISP.TSTAT0 must be non-zero (0xfff / 0x80fff), never 0x0
  onu gpeiqsg 3             # IQM UNI 3 queue must drain (qf=0 qocc=0 pocc=0)
  ```
