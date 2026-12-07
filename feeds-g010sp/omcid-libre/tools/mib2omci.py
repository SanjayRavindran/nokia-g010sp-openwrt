#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Convert a `meg` dump into baseline OMCI frames.

OLT order: MIB reset, T-CONT (only if --alloc is given), bridge
service, GEM CTP, IW TP, mapper, VLAN filter, bridge port, extended VLAN
and finally the PPTP UNI Set. The referent comes before the pointer.
The T-CONTs (262) and the queues (277) are not in the carrier's dump: the
queues are already in the custom.ini baseline; the alloc-id is a parameter
(--alloc) and is never invented when omitted.

The attribute metadata copies size and access from src/classes.c. The host
test validates the frames with the codec. ME 134 is emitted: only the
attributes the codec lets be written. The MAC (attribute 1) is read-only
and never goes into a frame, stderr or the repo. The other sensitive
classes (137, 148, 157, 347, 65530) are omitted. The dump is read from
outside the tree.
"""

import argparse
import os
import sys

# (size, kind, flags). kind: I entero, O octetos, T tabla.
# flags: C set-by-create, W writable. Must match classes.c.
ATTRS = {
    11: [
        (1, "I", "W"), (1, "I", ""), (1, "I", "W"), (1, "I", "W"),
        (1, "I", "W"), (1, "I", ""), (1, "I", ""), (2, "I", "W"),
        (1, "I", "W"), (2, "I", "W"), (1, "I", "W"), (1, "I", "W"),
        (1, "I", "W"), (1, "I", "W"), (1, "I", "W"),
    ],
    45: [
        (1, "I", "CW"), (1, "I", "CW"), (1, "I", "CW"), (2, "I", "CW"),
        (2, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"), (1, "I", "CW"),
        (1, "I", "CW"), (4, "I", "CW"),
    ],
    47: [
        (2, "I", "CW"), (1, "I", "CW"), (1, "I", "CW"), (2, "I", "CW"),
        (2, "I", "CW"), (2, "I", "CW"), (1, "I", "CW"), (1, "I", "CW"),
        (1, "I", "CW"), (6, "O", ""), (2, "I", "W"), (2, "I", "W"),
        (1, "I", "CW"), (2, "I", "CW"),
    ],
    84: [(24, "O", "CW"), (1, "I", "CW"), (1, "I", "CW")],
    134: [
        (1, "I", "W"), (6, "O", ""), (25, "O", "W"), (4, "I", "W"),
        (4, "I", "W"), (4, "I", "W"), (4, "I", "W"), (4, "I", "W"),
        (4, "I", ""), (4, "I", ""), (4, "I", ""), (4, "I", ""),
        (4, "I", ""), (25, "O", ""), (25, "O", ""), (2, "I", "W"),
    ],
    130: [
        (2, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"),
        (2, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"),
        (2, "I", "CW"), (1, "I", "CW"), (24, "O", "W"), (1, "I", "CW"),
        (1, "I", "CW"),
    ],
    171: [
        (1, "I", "CW"), (2, "I", ""), (2, "I", "W"), (2, "I", "W"),
        (1, "I", "W"), (16, "T", "W"), (2, "I", "CW"), (24, "O", "W"),
        (1, "I", "C"), (28, "T", "W"),
    ],
    262: [(2, "I", "W"), (1, "I", ""), (1, "I", "W")],
    266: [
        (2, "I", "CW"), (1, "I", "CW"), (2, "I", "CW"), (2, "I", "CW"),
        (1, "I", ""), (1, "I", ""), (2, "I", "CW"), (1, "I", "W"),
    ],
    268: [
        (2, "I", "CW"), (2, "I", "CW"), (1, "I", "CW"), (2, "I", "CW"),
        (2, "I", "CW"), (1, "I", ""), (2, "I", "CW"), (1, "I", ""),
        (2, "I", "CW"), (1, "I", "CW"),
    ],
}

ALLOW_CREATE = {45, 47, 84, 130, 171, 266, 268}
# The custom.ini baseline already has these instances. They are not created.
BASELINE_SET = {11, 134, 262}
# 134 is not here: it is emitted. These others may carry credentials and this
# carrier dump does not use them.
SENSITIVE = {137, 148, 157, 347, 65530}
# Referent before the pointer. 262 is separate, only with --alloc.
# 134 goes last: it is baseline, not a bridge pointer.
GROUP = [45, 268, 266, 130, 84, 47, 171, 11, 134]

OMCI_CONTENTS = 32
OMCI_FRAME = 48
MT_CREATE = 4
MT_SET = 8
MT_MIB_RESET = 15
AR = 0x40
DEVICE = 0x0A


class DumpError(Exception):
    pass


def be(n, value):
    if value < 0 or value >= 1 << (8 * n):
        raise DumpError("%u-byte value out of range" % n)
    return value.to_bytes(n, "big")


def mask_bit(index):
    return 1 << (15 - index)


def frame(tci, mt, class_id, inst, contents):
    if len(contents) > OMCI_CONTENTS:
        raise DumpError("contenido OMCI de %u bytes" % len(contents))
    raw = bytearray(OMCI_FRAME)
    raw[0:2] = be(2, tci & 0xFFFF)
    raw[2] = (mt & 0x1F) | AR
    raw[3] = DEVICE
    raw[4:6] = be(2, class_id)
    raw[6:8] = be(2, inst)
    raw[8:8 + len(contents)] = contents
    raw[40:44] = be(4, 40)
    return bytes(raw)


def hex_tokens(line):
    out = []
    for tok in line.split():
        if not tok.startswith("0x"):
            break
        out.append(int(tok, 16))
    return out


def is_attr_header(row):
    """Attribute header of the meg. Index 0..9 is indented; 10+ starts in column 0."""
    if not row or row.startswith("###") or row.startswith("---"):
        return False
    head = row.split()
    if len(head) < 3 or not head[0].isdigit():
        return False
    has_size = False
    has_type = False
    for tok in head:
        if tok.endswith("b") and tok[:-1].isdigit():
            has_size = True
        elif tok in ("UINT", "ENUM", "PTR", "BF", "STR", "TBL"):
            has_type = True
    return has_size and has_type


def parse_dump(path):
    """Returns a list of (class, inst, {index: value}). The value is an int, bytes or a list of rows."""
    try:
        text = open(path, "r", encoding="utf-8", errors="replace").read().splitlines()
    except OSError as exc:
        raise DumpError("could not read the dump: %s" % exc) from exc
    mes = []
    i = 0
    while i < len(text):
        line = text[i]
        if not line.startswith("### meg "):
            i += 1
            continue
        parts = line.split()
        if len(parts) != 4:
            raise DumpError("cabecera meg ilegible")
        class_id = int(parts[2], 0)
        inst = int(parts[3], 0)
        attrs = {}
        i += 1
        while i < len(text) and not text[i].startswith("### meg "):
            row = text[i]
            if not is_attr_header(row):
                i += 1
                continue
            head = row.split()
            index = int(head[0])
            kind = "I"
            size = None
            for tok in head:
                if tok.endswith("b") and tok[:-1].isdigit():
                    size = int(tok[:-1])
                elif tok in ("UINT", "ENUM", "PTR", "BF"):
                    kind = "I"
                elif tok == "STR":
                    kind = "O"
                elif tok == "TBL":
                    kind = "T"
            i += 1
            blobs = []
            while (i < len(text) and not text[i].startswith("### meg ")
                   and not text[i].startswith("---") and not is_attr_header(text[i])):
                raw = text[i]
                if raw.startswith("   \\") or raw.startswith("\t\\"):
                    i += 1
                    continue
                toks = hex_tokens(raw.strip())
                if toks:
                    blobs.append(toks)
                i += 1
            attrs[index] = decode_attr(class_id, inst, index, kind, size, blobs)
        mes.append((class_id, inst, attrs))
    if not mes:
        raise DumpError("the dump has no meg blocks")
    return mes


def int_value(blobs, size):
    toks = []
    for blob in blobs:
        toks.extend(blob)
    if len(toks) == 1:
        return toks[0]
    if size and len(toks) == size and all(t <= 0xFF for t in toks):
        value = 0
        for tok in toks:
            value = (value << 8) | tok
        return value
    raise DumpError("%u-byte integer with %u tokens" % (size or 0, len(toks)))


def decode_attr(class_id, inst, index, kind, size, blobs):
    spec = ATTRS.get(class_id)
    if spec is None or index >= len(spec):
        return ("skip", b"")
    esize, ekind, _flags = spec[index]
    if size is not None and size != esize:
        raise DumpError("class %u me %u attr %u: the dump says %u bytes and the codec %u" % (
            class_id, inst, index, size, esize))
    if ekind == "I":
        if not blobs:
            raise DumpError("attribute without a value")
        return ("int", int_value(blobs, esize))
    if kind == "T" or ekind == "T":
        flat = []
        for toks in blobs:
            if any(t > 0xFF for t in toks):
                raise DumpError("table row with a wide integer")
            flat.extend(toks)
        if len(flat) % esize:
            raise DumpError("class %u me %u attr %u table does not close into rows of %u" % (
                class_id, inst, index, esize))
        rows = [bytes(flat[n:n + esize]) for n in range(0, len(flat), esize)]
        return ("rows", rows)
    if ekind == "O" or kind == "O":
        flat = []
        for toks in blobs:
            if any(t > 0xFF for t in toks):
                raise DumpError("octeto ancho")
            flat.extend(toks)
        if len(flat) > esize:
            raise DumpError("extra octets in class %u attr %u" % (class_id, index))
        return ("bytes", bytes(flat).ljust(esize, b"\x00"))
    if not blobs or not blobs[0]:
        raise DumpError("attribute without a value")
    return ("int", blobs[0][0])


def attr_bytes(spec, value):
    size, kind, _flags = spec
    tag, payload = value
    if tag == "skip":
        return b"\x00" * size
    if kind == "T":
        return None
    if kind == "O":
        if tag != "bytes":
            raise DumpError("se esperaban octetos")
        return payload
    if tag != "int":
        raise DumpError("an integer was expected")
    return be(size, payload)


def is_zero(spec, value):
    raw = attr_bytes(spec, value)
    return raw is not None and raw == b"\x00" * spec[0]


def pack_sets(class_id, inst, items):
    """items: list of (index, bytes). Split into several Sets if they do not fit in 32."""
    frames = []
    mask = 0
    body = b""
    for index, raw in items:
        bit = mask_bit(index)
        if mask & bit:
            raise DumpError("attribute repeated in a Set")
        if 2 + len(body) + len(raw) > OMCI_CONTENTS:
            if not body:
                raise DumpError("un atributo does not fit en un Set")
            contents = be(2, mask) + body
            frames.append((MT_SET, class_id, inst, contents))
            mask = 0
            body = b""
        mask |= bit
        body += raw
    if body:
        frames.append((MT_SET, class_id, inst, be(2, mask) + body))
    return frames


def emit_me(class_id, inst, attrs, allocs):
    spec = ATTRS[class_id]
    out = []
    if class_id in ALLOW_CREATE:
        body = b""
        for i, sp in enumerate(spec):
            if "C" not in sp[2]:
                continue
            value = attrs.get(i, ("int", 0) if sp[1] == "I" else ("bytes", b"\x00" * sp[0]))
            if sp[1] == "T":
                raise DumpError("tabla set-by-create no cabe en un Create")
            raw = attr_bytes(sp, value)
            body += raw
        if len(body) > OMCI_CONTENTS:
            raise DumpError("Create de %u/%u ocupa %u bytes" % (class_id, inst, len(body)))
        out.append((MT_CREATE, class_id, inst, body))
        sets = []
        for i, sp in enumerate(spec):
            if "W" not in sp[2] or "C" in sp[2]:
                continue
            if i not in attrs:
                continue
            if sp[1] == "T":
                _tag, rows = attrs[i]
                for row in rows:
                    out.extend(pack_sets(class_id, inst, [(i, row)]))
                continue
            if is_zero(sp, attrs[i]):
                continue
            sets.append((i, attr_bytes(sp, attrs[i])))
        out.extend(pack_sets(class_id, inst, sets))
        return out
    if class_id not in BASELINE_SET:
        return out
    sets = []
    for i, sp in enumerate(spec):
        if "W" not in sp[2]:
            continue
        if class_id == 262:
            if i != 0 or inst not in allocs:
                continue
            sets.append((i, be(sp[0], allocs[inst])))
            continue
        if i not in attrs or sp[1] == "T":
            continue
        sets.append((i, attr_bytes(sp, attrs[i])))
    out.extend(pack_sets(class_id, inst, sets))
    return out


def referenced(mes, class_id, index):
    found = []
    for c, inst, attrs in mes:
        if c != class_id or index not in attrs:
            continue
        tag, val = attrs[index]
        if tag == "int":
            found.append((inst, val))
    return found


def build(mes, allocs):
    by_class = {}
    skipped = []
    for class_id, inst, attrs in mes:
        if class_id in SENSITIVE or class_id not in ATTRS and class_id in SENSITIVE:
            skipped.append(class_id)
            continue
        if class_id in SENSITIVE:
            skipped.append(class_id)
            continue
        if class_id not in ATTRS:
            skipped.append(class_id)
            continue
        if class_id not in ALLOW_CREATE and class_id not in BASELINE_SET:
            skipped.append(class_id)
            continue
        by_class.setdefault(class_id, []).append((inst, attrs))
    # A sensitive class is not emitted even if it also has metadata.
    for class_id, inst, _attrs in mes:
        if class_id in SENSITIVE and class_id not in skipped:
            skipped.append(class_id)
    msgs = [(MT_MIB_RESET, 2, 0, b"")]
    for me, alloc in sorted(allocs.items()):
        msgs.extend(emit_me(262, me, {}, {me: alloc}))
    for class_id in GROUP:
        for inst, attrs in by_class.get(class_id, []):
            msgs.extend(emit_me(class_id, inst, attrs, allocs))
    raws = []
    tci = 1
    for mt, class_id, inst, contents in msgs:
        raws.append(frame(tci, mt, class_id, inst, contents))
        tci = (tci + 1) & 0xFFFF
        if tci == 0:
            tci = 1
    return raws, skipped


def summarize(mes, allocs, skipped, nframes):
    """Text without values. Includes no MAC or serial."""
    lines = []
    lines.append("tramas=%u" % nframes)
    have = {}
    for class_id, inst, _a in mes:
        have.setdefault(class_id, []).append(inst)
    for class_id in GROUP:
        ids = have.get(class_id, [])
        if ids:
            lines.append("clase %u: %u instancias" % (class_id, len(ids)))
    tconts = sorted({v for _i, v in referenced(mes, 268, 1)})
    usq = sorted({v for _i, v in referenced(mes, 268, 3)})
    dsq = sorted({v for _i, v in referenced(mes, 268, 6) if v})
    if tconts:
        shown = ", ".join("0x%04x" % t for t in tconts)
        if allocs:
            lines.append("T-CONT %s: Set de alloc-id por --alloc" % shown)
        else:
            lines.append("T-CONT %s: no --alloc, they stay at the baseline 0x00ff" % shown)
    if usq or dsq:
        lines.append("queues referenced and absent from the dump: US %s DS %s (baseline is used)" % (
            ",".join("0x%04x" % q for q in usq) or "-",
            ",".join("0x%04x" % q for q in dsq) or "-"))
    if 134 in have:
        lines.append("class 134: set of writable attributes; the MAC never goes into the frame")
    sens = sorted({c for c in skipped if c in SENSITIVE})
    if sens:
        lines.append("sensitive classes omitted (no attributes dumped): %s" %
                     ", ".join(str(c) for c in sens))
    other = sorted({c for c in skipped if c not in SENSITIVE and c not in ATTRS})
    if other:
        lines.append("no codec metadata, omitted: %s" %
                     ", ".join(str(c) for c in other))
    return "\n".join(lines)


def parse_alloc(items):
    out = {}
    for item in items:
        if "=" not in item:
            raise DumpError("--alloc es ME=VALOR")
        me_s, val_s = item.split("=", 1)
        me = int(me_s, 0)
        val = int(val_s, 0)
        if me > 0xFFFF or val > 0xFFFF:
            raise DumpError("alloc fuera de 16 bits")
        out[me] = val
    return out


def default_mib():
    home = os.environ.get("HOME", "")
    return os.path.join(home, "Software/ma5671a/re-sip/mib_2026-09-28.txt")


def main(argv):
    p = argparse.ArgumentParser(description="Volcado meg → tramas OMCI baseline")
    p.add_argument("--mib", default=default_mib(), help="meg dump (outside the repo)")
    p.add_argument("-o", "--output", required=True, help="archivo de tramas de 48 bytes")
    p.add_argument("--alloc", action="append", default=[], metavar="ME=VALOR",
                   help="alloc-id of a baseline T-CONT; may be repeated")
    args = p.parse_args(argv)
    if not os.path.isfile(args.mib):
        sys.stderr.write("mib2omci: the dump is missing (%s); nothing generated\n" % args.mib)
        return 2
    try:
        allocs = parse_alloc(args.alloc)
        mes = parse_dump(args.mib)
        raws, skipped = build(mes, allocs)
    except DumpError as exc:
        sys.stderr.write("mib2omci: %s\n" % exc)
        return 1
    try:
        with open(args.output, "wb") as fh:
            for raw in raws:
                fh.write(raw)
    except OSError as exc:
        sys.stderr.write("mib2omci: could not write the output: %s\n" % exc)
        return 1
    sys.stderr.write(summarize(mes, allocs, skipped, len(raws)) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
