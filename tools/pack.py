#!/usr/bin/env python3
"""Build and replay FastOTA delta sidecars. No diff library runs on the device."""
import argparse
import hashlib
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "clients" / "desktop"))
from fastota.image import Image, records  # stdlib only

LITERAL = 0xFFFFFFFF
COPY = 0x80000000
MAX_RECORDS = 8192
ZEROS = re.compile(b"\0{96,}")


def chunks(base, target, algorithm):
    """Yield source and either additive bytes or literals."""
    if algorithm == "linear":
        # A constant-space fallback when no native suffix sorter is installed.
        shared = min(len(base), len(target))
        for pos in range(0, shared, 65535):
            end = min(pos + 65535, shared)
            a, b = base[pos:end], target[pos:end]
            yield pos, bytes(len(a)) if a == b else bytes((y - x) & 255 for x, y in zip(a, b))
        yield LITERAL, target[shared:]
        return
    from bsdiff4 import core

    control, diff, extra = core.diff(base, target)
    src = d = e = 0
    for i in range(0, len(control), 24):
        add, literal, seek = (core.decode_int64(control[j:j + 8]) for j in range(i, i + 24, 8))
        if add < 0 or literal < 0 or (add and (src < 0 or src + add > len(base))):
            raise ValueError("Invalid bsdiff source")
        if add:
            yield src, diff[d:d + add]
        if literal:
            yield LITERAL, extra[e:e + literal]
        src += add + seek
        d += add
        e += literal
    if d != len(diff) or e != len(extra):
        raise ValueError("Incomplete bsdiff result")


def encode(old, new, compact=True, algorithm="linear"):
    if old.product != new.product:
        raise ValueError("Product mismatch")
    patch = bytearray()
    count = 0

    def emit(src, data, copy=False):
        nonlocal count
        for start in range(0, len(data), 65535):
            piece = data[start:start + 65535]
            count += 1
            if count > MAX_RECORDS:
                raise ValueError("Too many records")
            address = src if src == LITERAL else src + start
            patch.extend(struct.pack("<IH", address | (COPY if copy else 0), len(piece)))
            if not copy:
                patch.extend(piece)

    for src, data in chunks(old.data, new.data, algorithm):
        if not compact or src == LITERAL:
            emit(src, data)
            continue
        start = 0
        for run in ZEROS.finditer(data):
            emit(src + start, data[start:run.start()])
            emit(src + run.start(), run.group(), True)
            start = run.end()
        emit(src + start, data[start:])
    wire = struct.pack("<I", len(new.data)) + old.data[-32:] + zlib.compress(patch, 9)
    # Use a separate decoder and compare every reconstructed byte before publishing.
    replay = bytearray()
    for src, size, payload in records(wire, compact, len(old.data)):
        if src == LITERAL:
            replay.extend(payload)
        elif not payload:
            replay.extend(old.data[src:src + size])
        else:
            replay.extend((a + b) & 255 for a, b in zip(old.data[src:src + size], payload))
    if replay != new.data:
        raise ValueError("Delta replay failed")
    tag = b"DP02" if compact else b"DP01"
    return tag + new.sha + hashlib.sha256(wire).digest() + wire


def build(old, new, compact=True, algorithm="auto"):
    algorithms = ["linear"] if algorithm == "auto" else [algorithm]
    if algorithm == "auto":
        try:
            from bsdiff4 import core  # noqa: F401
        except ImportError:
            pass
        else:
            algorithms.append("bsdiff")
    candidates = []
    for method in algorithms:
        try:
            candidates.append(encode(old, new, compact, method))
        except ValueError:
            if algorithm != "auto":
                raise
    if not candidates:
        raise ValueError("No valid patch. Use a full image instead.")
    return min(candidates, key=len)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("target", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--format", choices=("dp01", "dp02", "both"), default="dp02")
    parser.add_argument("--algorithm", choices=("linear", "bsdiff", "auto"), default="auto")
    args = parser.parse_args()
    old, new = (Image.parse(path.read_bytes()) for path in (args.base, args.target))
    out = args.output_dir or args.target.parent
    out.mkdir(parents=True, exist_ok=True)
    for compact in (True, False):
        if args.format != "both" and compact != (args.format == "dp02"):
            continue
        sidecar = build(old, new, compact, args.algorithm)
        wire = len(sidecar) - 68
        if wire >= len(new.data):
            raise SystemExit("Delta is larger than the image. Use full mode.")
        suffix = "dp2" if compact else "dp"
        path = out / f"{args.target.stem}.{old.data[-32:-24].hex()}.{suffix}"
        path.write_bytes(sidecar)
        print(f"{path.name}  {len(new.data)} -> {wire} wire bytes  {len(new.data) / wire:.1f}x")


if __name__ == "__main__":
    main()
