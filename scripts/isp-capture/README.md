# Upstream Router ISP SWDL & OMCI Push Capture (`isp-capture`)

Optional Python 3 companion service for a Linux/VyOS upstream router that pairs with `omcid-libre` `--swdl-remote <router-ip:port>`:

- **Zero-RAM ONT SWDL Streaming (`TCP`):** Accepts `SWDL` frames (`S`, `W`, `E`, `A`, `C`) from the stick, verifies ITU-T I.363.5 AAL5 CRC-32 (`0xFC891918` test vector), hashes SHA-256, scans file signatures/version strings, and writes binaries + JSON manifests off-device while `stage_ack` leaves the stick's SPI NOR flash completely untouched.
- **Real-Time OMCI Mutation Log (`UDP`):** Records every mutating/control OMCI message (`CREATE`, `DELETE`, `SET`, `MIB_RESET`, `SYNC_TIME`, `SWDL`, `ACTIVATE`, `COMMIT`, `REBOOT`, `TEST`, `SET_TABLE`) decoded by G.988 Managed Entity ID.
- **Debounced Provisioning Diffs:** Triggers a debounced snapshot (`gpon-status --json` + `/proc/driver/onu/gpe_*`) after OMCI changes and stores timestamped `diff.txt` snapshots only when ISP provisioning actually changes.

## Usage

1. On the upstream router (bind strictly to the dedicated ONT management interface, e.g. `192.168.250.1`):
   ```sh
   python3 isp_capture_daemon.py --bind-ip 192.168.250.1 --ont-ip 192.168.250.2 --port 8765 --base-dir /var/lib/gpon-isp-capture
   ```
2. On the Nokia G-010S-P stick (`omcid`):
   ```sh
   uci set omcid.main.swdl_policy='stage_ack'
   uci set omcid.main.swdl_remote='192.168.250.1:8765'
   uci commit omcid
   /etc/init.d/omcid restart
   ```
3. Inspect captures on the router:
   ```sh
   python3 isp_capture_ctl.py --base-dir /var/lib/gpon-isp-capture status
   python3 isp_capture_ctl.py --base-dir /var/lib/gpon-isp-capture swdl-list
   python3 isp_capture_ctl.py --base-dir /var/lib/gpon-isp-capture omci-log -n 50
   python3 isp_capture_ctl.py --base-dir /var/lib/gpon-isp-capture diff latest
   ```
