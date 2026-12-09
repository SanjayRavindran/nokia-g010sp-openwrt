#!/usr/bin/env python3
"""
Upstream Router ISP Push Capture Daemon for Nokia G-010S-P (OpenWrt)
- Receives OMCI SWDL (ME 7) TCP streams from --ont-ip without touching flash
- Receives real-time OMCI mutation UDP telemetry events
- Debounces & diffs normalized ONT GPE/OMCI provisioning snapshots
"""

import argparse
import datetime
import difflib
import hashlib
import json
import os
import re
import signal
import socket
import struct
import subprocess
import threading
import time
from pathlib import Path

DEFAULT_BASE_DIR = Path(os.environ.get("ISP_CAPTURE_DIR", "/var/lib/gpon-isp-capture"))
DEFAULT_BIND_IP = "192.168.250.1"
DEFAULT_PORT = 8765
DEFAULT_ONT_IP = "192.168.250.2"
DEBOUNCE_SECONDS = 10.0
PERIODIC_SECONDS = 6 * 3600.0

OMCI_ACTIONS = {
    4: "CREATE",
    6: "DELETE",
    8: "SET",
    15: "MIB_RESET",
    18: "TEST",
    19: "START_SWDL",
    20: "DL_SECTION",
    21: "END_SWDL",
    22: "ACTIVATE_SW",
    23: "COMMIT_SW",
    24: "SYNC_TIME",
    25: "REBOOT",
    29: "SET_TABLE",
}

G988_CLASSES = {
    2: "ONU Data",
    5: "Cardholder",
    6: "Circuit Pack",
    7: "Software Image",
    11: "PPTP Ethernet UNI",
    24: "Ethernet PM History",
    45: "MAC Bridge Service Profile",
    46: "MAC Bridge Config Data",
    47: "MAC Bridge Port Config Data",
    48: "MAC Bridge Port Designation Data",
    50: "MAC Bridge Port Bridge Table",
    51: "MAC Bridge PM History",
    52: "MAC Bridge Port PM History",
    79: "MAC Bridge Port Filter Preassign",
    84: "VLAN Tagging Filter Data",
    89: "Ethernet PM History 2",
    130: "IEEE 802.1p Mapper",
    131: "OLT-G",
    133: "ONU Power Shedding",
    134: "IP Host Config Data",
    136: "TCP/UDP Config Data",
    137: "Network Address",
    138: "VoIP Config Data",
    139: "VoIP Voice CTP",
    140: "Call Control PM History",
    141: "VoIP Line Status",
    142: "VoIP Media Profile",
    143: "RTP Profile Data",
    145: "Network Dial Plan Table",
    148: "Authentication Security Method",
    150: "SIP Agent Config Data",
    153: "SIP User Data",
    157: "Large String",
    171: "Ext VLAN Tagging Config Data",
    256: "ONU-G",
    257: "ONU2-G",
    262: "T-CONT",
    263: "ANI-G",
    266: "GEM Interworking TP",
    268: "GEM Port Network CTP",
    272: "Gal Ethernet Profile",
    277: "Priority Queue",
    278: "Traffic Scheduler",
    280: "Traffic Descriptor",
    281: "Multicast GEM Interworking TP",
    290: "Dot1X Port Extension",
    292: "Dot1X PM History Data",
    296: "Ethernet PM History 3",
    297: "Port Mapping Package",
    309: "Multicast Operations Profile",
    310: "Multicast Subscriber Config Info",
    311: "Multicast Subscriber Monitor",
    312: "FEC PM History Data",
    321: "Ethernet Frame Ext PM",
    322: "Ethernet Frame Ext PM 64-bit",
    329: "Virtual Ethernet Interface Point (VEIP)",
    334: "Enhanced Security Control",
    341: "GEM Port Network CTP PM History",
}


def build_aal5_crc32_table():
    table = []
    for i in range(256):
        crc = i << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
        table.append(crc)
    return table


CRC_TABLE = build_aal5_crc32_table()


def aal5_crc32_file(path: Path) -> int:
    crc = 0xFFFFFFFF
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(65536)
            if not chunk:
                break
            for b in chunk:
                crc = ((crc << 8) ^ CRC_TABLE[((crc >> 24) ^ b) & 0xFF]) & 0xFFFFFFFF
    return crc ^ 0xFFFFFFFF


def aal5_crc32_bytes(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in data:
        crc = ((crc << 8) ^ CRC_TABLE[((crc >> 24) ^ b) & 0xFF]) & 0xFFFFFFFF
    return crc ^ 0xFFFFFFFF


assert aal5_crc32_bytes(b"123456789") == 0xFC891918, "AAL5 CRC-32 self-test failed"


def utc_stamp() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d_%H%M%SZ")


def inspect_binary(path: Path) -> dict:
    sha = hashlib.sha256()
    head = b""
    strings = []
    str_re = re.compile(rb"[A-Za-z0-9][A-Za-z0-9_.:/\- ]{5,60}")
    interesting_kw = (
        b"u-boot", b"linux", b"openwrt", b"alcl", b"nokia", b"g-010",
        b"falcon", b"lantiq", b"squash", b"ver", b"rel",
    )
    magics = []
    magic_sigs = [
        (b"hsqs", "SquashFS-LE"),
        (b"sqsh", "SquashFS-BE"),
        (b"\x27\x05\x19\x56", "U-Boot uImage"),
        (b"\x7fELF", "ELF"),
        (b"\x19\x85", "JFFS2"),
        (b"UBI#", "UBI"),
        (b"\x1f\x8b\x08", "gzip"),
        (b"\x5d\x00\x00", "LZMA"),
        (b"HDR0", "Broadcom TRX"),
    ]
    scanned_bytes = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(65536)
            if not chunk:
                break
            if not head:
                head = chunk[:64]
            sha.update(chunk)
            if scanned_bytes < 512 * 1024:
                for sig, label in magic_sigs:
                    if sig in chunk and label not in magics:
                        magics.append(label)
                for m in str_re.finditer(chunk):
                    s = m.group(0)
                    low = s.lower()
                    if any(kw in low for kw in interesting_kw):
                        dec = s.decode("ascii", errors="ignore").strip()
                        if dec and dec not in strings:
                            strings.append(dec)
                            if len(strings) >= 24:
                                break
                scanned_bytes += len(chunk)

    return {
        "sha256": sha.hexdigest(),
        "head_hex": head[:16].hex(),
        "detected_formats": magics or ["unknown-raw"],
        "detected_strings": strings[:24],
    }


def normalize_snapshot(raw: dict) -> dict:
    st = raw.get("gpon_status") or {}
    return {
        "ploam": st.get("ploam"),
        "onu_id": st.get("onu_id"),
        "vlans": sorted(st.get("vlans") or []),
        "tconts": st.get("tconts") or [],
        "ext_vlan": st.get("ext_vlan"),
        "gems": [
            {
                "gpix": g.get("gpix"),
                "gem_id": g.get("gem_id"),
                "dir": g.get("dir"),
                "mc": g.get("mc"),
                "omci": g.get("omci"),
                "enc": g.get("enc"),
            }
            for g in (st.get("gems") or [])
        ],
        "bridge_ports": [
            {
                "idx": b.get("idx"),
                "tp_type": b.get("tp_type"),
                "tp_ptr": b.get("tp_ptr"),
                "learning_en": b.get("learning_en"),
                "tag_f_eg": b.get("tag_f_eg"),
                "tag_f_in": b.get("tag_f_in"),
                "eg_untag_drop": b.get("eg_untag_drop"),
                "in_untag_drop": b.get("in_untag_drop"),
            }
            for b in (st.get("bridge_ports") or [])
        ],
        "microcode_parity": st.get("microcode_parity"),
        "omcid": {
            "mib_profile": (st.get("omcid") or {}).get("mib_profile") or (raw.get("omcid_status") or {}).get("mib_profile"),
            "olt_vendor": (raw.get("omcid_status") or {}).get("olt_vendor"),
            "me_count": (raw.get("omcid_status") or {}).get("me_count"),
            "swdl_policy": (raw.get("omcid_status") or {}).get("swdl_policy"),
            "swdl_remote": (raw.get("omcid_status") or {}).get("swdl_remote"),
            "upload_done": (raw.get("omcid_status") or {}).get("upload_done"),
            "sip_server": (raw.get("omcid_status") or {}).get("sip_server"),
        },
        "proc_tables": raw.get("proc_tables") or {},
    }


def recv_exact(conn: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise EOFError("unexpected EOF on SWDL socket")
        buf.extend(chunk)
    return bytes(buf)


class CaptureService:
    def __init__(self, base_dir: Path, bind_ip: str, port: int, ont_ip: str, allow_loopback: bool = False):
        self.base_dir = base_dir
        self.swdl_dir = base_dir / "swdl"
        self.omci_dir = base_dir / "omci"
        self.snap_dir = base_dir / "snapshots"
        self.events_file = self.omci_dir / "events.jsonl"
        self.latest_norm_file = self.snap_dir / "latest_norm.json"
        self.bind_ip = bind_ip
        self.port = port
        self.ont_ip = ont_ip
        self.allowed_peers = {ont_ip}
        if allow_loopback:
            self.allowed_peers.add("127.0.0.1")
        self.events_lock = threading.Lock()
        self.snap_lock = threading.Lock()
        self.debounce_timer = None
        self.stop_event = threading.Event()

    def ensure_dirs(self):
        for d in (self.base_dir, self.swdl_dir, self.omci_dir, self.snap_dir):
            d.mkdir(parents=True, exist_ok=True)

    def append_event(self, ev: dict):
        self.omci_dir.mkdir(parents=True, exist_ok=True)
        line = json.dumps(ev, separators=(",", ":"), sort_keys=True) + "\n"
        with self.events_lock:
            with self.events_file.open("a", encoding="utf-8") as fh:
                fh.write(line)

    def find_latest_manifest_for_inst(self, inst: int):
        if not self.swdl_dir.exists():
            return None
        candidates = sorted(self.swdl_dir.glob(f"*-me7_{inst:04x}.json"), reverse=True)
        if candidates:
            return candidates[0]
        all_json = sorted(self.swdl_dir.glob("*.json"), reverse=True)
        return all_json[0] if all_json else None

    def schedule_debounced_snapshot(self):
        with self.snap_lock:
            if self.debounce_timer is not None:
                self.debounce_timer.cancel()
            self.debounce_timer = threading.Timer(DEBOUNCE_SECONDS, lambda: self.snapshot_ont("omci_debounce"))
            self.debounce_timer.daemon = True
            self.debounce_timer.start()

    def snapshot_ont(self, reason: str = "manual") -> dict:
        with self.snap_lock:
            self.snap_dir.mkdir(parents=True, exist_ok=True)
            remote_cmd = r"""
echo "__GPON_STATUS__"
gpon-status --json 2>/dev/null || echo "{}"
echo "__OMCID_STATUS__"
cat /var/run/omcid/status.json 2>/dev/null || echo "{}"
for t in gpe_extvlan gpe_vlantreatment gpe_bridgeport gpe_dsgem gpe_usgem gpe_tagg; do
    echo "__PROC_${t}__"
    cat /proc/driver/onu/$t 2>/dev/null || true
done
echo "__SWDL_TMP__"
ls -1 /tmp/omcid-swdl 2>/dev/null || true
"""
            proc = subprocess.run(
                [
                    "ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
                    "-o", "StrictHostKeyChecking=no", f"root@{self.ont_ip}", remote_cmd,
                ],
                capture_output=True, text=True, timeout=20,
            )
            if proc.returncode != 0:
                return {"ok": False, "error": proc.stderr.strip() or f"ssh exit {proc.returncode}"}

            sections = {}
            cur_key = None
            for line in proc.stdout.splitlines():
                if line.startswith("__") and line.endswith("__"):
                    cur_key = line.strip("_")
                    sections[cur_key] = []
                elif cur_key is not None:
                    sections[cur_key].append(line)

            def parse_json_sec(k):
                txt = "\n".join(sections.get(k, [])).strip()
                try:
                    return json.loads(txt) if txt else {}
                except Exception:
                    return {}

            proc_tables = {}
            for t in ("gpe_extvlan", "gpe_vlantreatment", "gpe_bridgeport", "gpe_dsgem", "gpe_usgem", "gpe_tagg"):
                proc_tables[t] = "\n".join(sections.get(f"PROC_{t}", [])).strip()

            fallback_files = [x.strip() for x in sections.get("SWDL_TMP", []) if x.strip()]
            swept = []
            for fn in fallback_files:
                if not re.match(r"^[A-Za-z0-9_.-]+$", fn):
                    continue
                self.swdl_dir.mkdir(parents=True, exist_ok=True)
                dst = self.swdl_dir / f"fallback-{utc_stamp()}-{fn}"
                scp_res = subprocess.run(
                    [
                        "scp", "-O", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
                        f"root@{self.ont_ip}:/tmp/omcid-swdl/{fn}", str(dst),
                    ],
                    capture_output=True, text=True, timeout=60,
                )
                if scp_res.returncode == 0:
                    swept.append(dst.name)
                    subprocess.run(
                        [
                            "ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
                            f"root@{self.ont_ip}", f"rm -f /tmp/omcid-swdl/{fn}",
                        ],
                        capture_output=True, text=True, timeout=10,
                    )

            full_obj = {
                "captured_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                "reason": reason,
                "gpon_status": parse_json_sec("GPON_STATUS"),
                "omcid_status": parse_json_sec("OMCID_STATUS"),
                "proc_tables": proc_tables,
                "swept_fallback": swept,
            }
            norm_obj = normalize_snapshot(full_obj)
            norm_str = json.dumps(norm_obj, indent=2, sort_keys=True) + "\n"

            prev_str = self.latest_norm_file.read_text(encoding="utf-8") if self.latest_norm_file.exists() else ""
            if norm_str == prev_str and reason not in ("force",):
                return {"ok": True, "changed": False, "swept": swept}

            diff_lines = list(difflib.unified_diff(
                prev_str.splitlines(keepends=True),
                norm_str.splitlines(keepends=True),
                fromfile="previous/norm.json",
                tofile="current/norm.json",
            ))
            snap_id = utc_stamp()
            sdir = self.snap_dir / snap_id
            sdir.mkdir(parents=True, exist_ok=True)
            (sdir / "full.json").write_text(json.dumps(full_obj, indent=2) + "\n", encoding="utf-8")
            (sdir / "norm.json").write_text(norm_str, encoding="utf-8")
            diff_txt = "".join(diff_lines) if prev_str else "# Initial baseline provisioning snapshot\n"
            (sdir / "diff.txt").write_text(diff_txt, encoding="utf-8")
            self.latest_norm_file.write_text(norm_str, encoding="utf-8")
            return {"ok": True, "changed": norm_str != prev_str, "snapshot_id": snap_id, "swept": swept}

    def handle_tcp_client(self, conn: socket.socket, peer: tuple):
        if peer[0] not in self.allowed_peers:
            conn.close()
            return
        try:
            conn.settimeout(30.0)
            hdr = recv_exact(conn, 5)
            if hdr[:4] != b"SWDL":
                return
            kind = chr(hdr[4])
            if kind in ("A", "C"):
                body = recv_exact(conn, 3)
                inst, pol = struct.unpack("!HB", body)
                ev_name = "ACTIVATE_SW" if kind == "A" else "COMMIT_SW"
                now_utc = datetime.datetime.now(datetime.timezone.utc).isoformat()
                mf = self.find_latest_manifest_for_inst(inst)
                if mf:
                    try:
                        data = json.loads(mf.read_text(encoding="utf-8"))
                        data["activated_utc" if kind == "A" else "committed_utc"] = now_utc
                        data["policy"] = "stage_ack" if pol == 1 else "reject"
                        mf.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
                    except Exception:
                        pass
                self.append_event({
                    "ts_utc": now_utc,
                    "source": "tcp_swdl",
                    "event": ev_name,
                    "class_id": 7,
                    "class_name": G988_CLASSES.get(7, "Software Image"),
                    "instance": inst,
                    "policy": "stage_ack" if pol == 1 else "reject",
                })
                return

            if kind != "S":
                return

            s_body = recv_exact(conn, 13)
            inst, total_size, window, started_epoch, pol = struct.unpack("!HIHIB", s_body)
            if total_size == 0 or total_size > 64 * 1024 * 1024:
                conn.sendall(b"\x01")
                return

            self.swdl_dir.mkdir(parents=True, exist_ok=True)
            stamp = utc_stamp()
            stem = f"swdl-{stamp}-me7_{inst:04x}"
            part_path = self.swdl_dir / f"{stem}.bin.part"
            final_path = self.swdl_dir / f"{stem}.bin"
            meta_path = self.swdl_dir / f"{stem}.json"

            fd = os.open(str(part_path), os.O_CREAT | os.O_TRUNC | os.O_RDWR, 0o644)
            bytes_written = 0
            sections = 0
            try:
                conn.sendall(b"\x00")
                while True:
                    m_hdr = recv_exact(conn, 5)
                    if m_hdr[:4] != b"SWDL":
                        raise ValueError("bad SWDL frame magic")
                    mk = chr(m_hdr[4])
                    if mk == "W":
                        wh = recv_exact(conn, 6)
                        off, slen = struct.unpack("!IH", wh)
                        data = recv_exact(conn, slen) if slen else b""
                        if off + slen <= total_size and slen > 0:
                            os.pwrite(fd, data, off)
                            bytes_written += slen
                            sections += 1
                    elif mk == "E":
                        eb = recv_exact(conn, 10)
                        e_inst, want_crc, e_size = struct.unpack("!HII", eb)
                        os.ftruncate(fd, e_size if e_size <= total_size else total_size)
                        os.fsync(fd)
                        os.close(fd)
                        fd = -1
                        local_crc = aal5_crc32_file(part_path)
                        crc_ok = (e_size == total_size and local_crc == want_crc)
                        part_path.rename(final_path)
                        info = inspect_binary(final_path)
                        manifest = {
                            "file": final_path.name,
                            "captured_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                            "me7_instance": e_inst,
                            "size": e_size,
                            "window": window,
                            "sections": sections,
                            "bytes_received": bytes_written,
                            "started_epoch": started_epoch,
                            "crc_olt": f"{want_crc:08x}",
                            "crc_local": f"{local_crc:08x}",
                            "crc_ok": crc_ok,
                            "policy": "stage_ack" if pol == 1 else "reject",
                            "flash_untouched": True,
                            **info,
                        }
                        meta_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
                        conn.sendall(struct.pack("!IB", local_crc, 1 if crc_ok else 0))
                        self.append_event({
                            "ts_utc": manifest["captured_utc"],
                            "source": "tcp_swdl",
                            "event": "END_SWDL",
                            "class_id": 7,
                            "class_name": G988_CLASSES.get(7, "Software Image"),
                            "instance": e_inst,
                            "size": e_size,
                            "crc_ok": crc_ok,
                            "file": final_path.name,
                            "sha256": manifest["sha256"],
                        })
                        self.schedule_debounced_snapshot()
                        break
                    else:
                        raise ValueError(f"unexpected SWDL cmd {mk}")
            finally:
                if fd >= 0:
                    try:
                        os.close(fd)
                    except OSError:
                        pass
        except Exception as exc:
            self.append_event({
                "ts_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                "source": "tcp_swdl",
                "event": "SWDL_STREAM_ERROR",
                "error": str(exc),
            })
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def tcp_server_loop(self):
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind((self.bind_ip, self.port))
        srv.listen(16)
        srv.settimeout(1.0)
        while not self.stop_event.is_set():
            try:
                conn, peer = srv.accept()
                threading.Thread(target=self.handle_tcp_client, args=(conn, peer), daemon=True).start()
            except socket.timeout:
                continue
            except OSError:
                break
        srv.close()

    def udp_server_loop(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind((self.bind_ip, self.port))
        sock.settimeout(1.0)
        while not self.stop_event.is_set():
            try:
                payload, peer = sock.recvfrom(4096)
                if peer[0] not in self.allowed_peers:
                    continue
                ev = json.loads(payload.decode("utf-8", errors="replace").strip())
                if ev.get("type") != "omci_event":
                    continue
                act = int(ev.get("action", 0))
                cid = int(ev.get("class_id", 0))
                self.append_event({
                    "ts_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    "source": "udp_omci",
                    "action": act,
                    "action_name": OMCI_ACTIONS.get(act, f"ACT_{act}"),
                    "class_id": cid,
                    "class_name": G988_CLASSES.get(cid, f"ME_{cid}"),
                    "instance": ev.get("instance"),
                    "tci": ev.get("tci"),
                    "rc": ev.get("rc"),
                    "req_hex": ev.get("req_hex", ""),
                    "resp_hex": ev.get("resp_hex", ""),
                })
                self.schedule_debounced_snapshot()
            except socket.timeout:
                continue
            except Exception:
                continue
        sock.close()

    def periodic_loop(self):
        try:
            self.snapshot_ont("startup")
        except Exception:
            pass
        while not self.stop_event.wait(PERIODIC_SECONDS):
            try:
                self.snapshot_ont("periodic_6h")
            except Exception:
                pass


def main():
    parser = argparse.ArgumentParser(description="Upstream ISP SWDL & OMCI Capture Daemon")
    parser.add_argument("--bind-ip", default=DEFAULT_BIND_IP)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--ont-ip", default=DEFAULT_ONT_IP)
    parser.add_argument("--base-dir", default=str(DEFAULT_BASE_DIR))
    parser.add_argument("--allow-loopback-test", action="store_true")
    args = parser.parse_args()

    svc = CaptureService(
        base_dir=Path(args.base_dir),
        bind_ip=args.bind_ip,
        port=args.port,
        ont_ip=args.ont_ip,
        allow_loopback=args.allow_loopback_test,
    )
    svc.ensure_dirs()

    def handle_sig(_signum, _frame):
        svc.stop_event.set()

    signal.signal(signal.SIGTERM, handle_sig)
    signal.signal(signal.SIGINT, handle_sig)

    t_tcp = threading.Thread(target=svc.tcp_server_loop, daemon=True)
    t_udp = threading.Thread(target=svc.udp_server_loop, daemon=True)
    t_per = threading.Thread(target=svc.periodic_loop, daemon=True)
    t_tcp.start()
    t_udp.start()
    t_per.start()

    while not svc.stop_event.is_set():
        time.sleep(0.5)
    t_tcp.join(timeout=2.0)
    t_udp.join(timeout=2.0)


if __name__ == "__main__":
    main()
