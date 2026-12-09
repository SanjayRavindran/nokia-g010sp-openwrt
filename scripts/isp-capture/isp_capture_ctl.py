#!/usr/bin/env python3
"""
ISP Capture Inspector CLI (isp-capture-ctl)
Inspects captured OLT SWDL binaries, live OMCI mutations, and ONT provisioning diffs.
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

DEFAULT_BASE_DIR = Path(os.environ.get("ISP_CAPTURE_DIR", "/var/lib/gpon-isp-capture"))


def cmd_status(args):
    base = Path(args.base_dir)
    swdl_dir = base / "swdl"
    events_file = base / "omci" / "events.jsonl"
    snap_dir = base / "snapshots"
    svc = subprocess.run(["systemctl", "is-active", "isp-capture"], capture_output=True, text=True)
    df = subprocess.run(["df", "-h", str(base)], capture_output=True, text=True)
    swdl_bins = sorted(swdl_dir.glob("*.bin")) if swdl_dir.exists() else []
    ev_cnt = 0
    if events_file.exists():
        with events_file.open("r", encoding="utf-8", errors="ignore") as fh:
            ev_cnt = sum(1 for _ in fh)
    snaps = sorted([p for p in snap_dir.iterdir() if p.is_dir()]) if snap_dir.exists() else []
    print(f"Service (isp-capture): {svc.stdout.strip() or svc.stderr.strip()}")
    print(f"Storage Path:          {base}")
    for line in df.stdout.splitlines()[1:]:
        print(f"Disk Free:             {line}")
    print(f"Captured SWDL Bins:    {len(swdl_bins)}")
    print(f"OMCI Events Logged:    {ev_cnt}")
    print(f"Provisioning Snaps:    {len(snaps)} (latest: {snaps[-1].name if snaps else 'none'})")


def cmd_swdl_list(args):
    swdl_dir = Path(args.base_dir) / "swdl"
    metas = sorted(swdl_dir.glob("*.json"), reverse=True) if swdl_dir.exists() else []
    if not metas:
        print("No OLT SWDL binaries captured yet.")
        return
    for mp in metas:
        try:
            m = json.loads(mp.read_text(encoding="utf-8"))
            print(
                f"{m.get('file')} | size={m.get('size')} B | crc_ok={m.get('crc_ok')} "
                f"| crc={m.get('crc_local')} | act={m.get('activated_utc','-')} "
                f"| commit={m.get('committed_utc','-')} | fmt={','.join(m.get('detected_formats', []))}"
            )
        except Exception as exc:
            print(f"{mp.name}: {exc}")


def cmd_swdl_inspect(args):
    swdl_dir = Path(args.base_dir) / "swdl"
    metas = sorted(swdl_dir.glob("*.json"), reverse=True) if swdl_dir.exists() else []
    if not metas:
        print("No SWDL manifests available.")
        return
    target = metas[0]
    if args.name and args.name != "latest":
        cand = swdl_dir / (args.name if args.name.endswith(".json") else args.name.replace(".bin", "") + ".json")
        if not cand.exists():
            print(f"Not found: {cand}", file=sys.stderr)
            sys.exit(1)
        target = cand
    print(target.read_text(encoding="utf-8"))


def cmd_omci_log(args):
    events_file = Path(args.base_dir) / "omci" / "events.jsonl"
    if not events_file.exists():
        print("No OMCI events logged yet.")
        return
    lines = events_file.read_text(encoding="utf-8", errors="ignore").splitlines()
    for line in lines[-args.limit:]:
        try:
            ev = json.loads(line)
            if ev.get("source") == "tcp_swdl":
                print(
                    f"[{ev.get('ts_utc')}] TCP_SWDL {ev.get('event')} "
                    f"inst=0x{int(ev.get('instance', 0)):04x} "
                    f"{ev.get('file','')} sha256={str(ev.get('sha256',''))[:12]}"
                )
            else:
                print(
                    f"[{ev.get('ts_utc')}] {ev.get('action_name')}({ev.get('action')}) "
                    f"ME {ev.get('class_id')} ({ev.get('class_name')}) "
                    f"inst=0x{int(ev.get('instance', 0)):04x} rc={ev.get('rc')} req={str(ev.get('req_hex',''))[:24]}"
                )
        except Exception:
            print(line)


def cmd_snapshots(args):
    snap_dir = Path(args.base_dir) / "snapshots"
    snaps = sorted([p for p in snap_dir.iterdir() if p.is_dir()]) if snap_dir.exists() else []
    if not snaps:
        print("No provisioning snapshots saved yet.")
        return
    for s in snaps:
        reason = "-"
        fp = s / "full.json"
        if fp.exists():
            try:
                reason = json.loads(fp.read_text(encoding="utf-8")).get("reason", "-")
            except Exception:
                pass
        dp = s / "diff.txt"
        dlines = len(dp.read_text(encoding="utf-8").splitlines()) if dp.exists() else 0
        print(f"{s.name} | reason={reason} | diff_lines={dlines}")


def cmd_diff(args):
    snap_dir = Path(args.base_dir) / "snapshots"
    snaps = sorted([p for p in snap_dir.iterdir() if p.is_dir()]) if snap_dir.exists() else []
    if not snaps:
        print("No provisioning snapshots saved yet.")
        return
    target = snaps[-1]
    if args.snapshot_id and args.snapshot_id != "latest":
        cand = snap_dir / args.snapshot_id
        if not cand.is_dir():
            print(f"Snapshot not found: {args.snapshot_id}", file=sys.stderr)
            sys.exit(1)
        target = cand
    dp = target / "diff.txt"
    print(f"=== Snapshot {target.name} ===")
    print(dp.read_text(encoding="utf-8") if dp.exists() else "(no diff.txt)")


def cmd_snapshot_now(args):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import isp_capture_daemon as d
    svc = d.CaptureService(Path(args.base_dir), "192.168.250.1", 8765, args.ont_ip)
    res = svc.snapshot_ont("manual_cli")
    print(json.dumps(res, indent=2))


def main():
    p = argparse.ArgumentParser(prog="isp-capture-ctl", description="Inspect ISP SWDL & OMCI captures")
    p.add_argument("--base-dir", default=str(DEFAULT_BASE_DIR))
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status").set_defaults(fn=cmd_status)
    sub.add_parser("swdl-list").set_defaults(fn=cmd_swdl_list)
    si = sub.add_parser("swdl-inspect")
    si.add_argument("name", nargs="?", default="latest")
    si.set_defaults(fn=cmd_swdl_inspect)
    ol = sub.add_parser("omci-log")
    ol.add_argument("-n", "--limit", type=int, default=50)
    ol.set_defaults(fn=cmd_omci_log)
    sub.add_parser("snapshots").set_defaults(fn=cmd_snapshots)
    df = sub.add_parser("diff")
    df.add_argument("snapshot_id", nargs="?", default="latest")
    df.set_defaults(fn=cmd_diff)
    sn = sub.add_parser("snapshot-now")
    sn.add_argument("--ont-ip", default="192.168.250.2")
    sn.set_defaults(fn=cmd_snapshot_now)
    args = p.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
