#!/usr/bin/env python3
"""Prepare a self-contained XZ01 OTA sidecar for a complete C3 application."""
import argparse
import hashlib
import lzma
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "clients" / "desktop"))
from fastota.image import Image, xz_wire


def candidates(target, best):
    yield xz_wire(target)
    if not best:
        return
    yield xz_wire(target, 3, 1, 2)
    yield xz_wire(target, 3, 0, 2)
    # Run the extra searches only when preparing a sidecar offline.
    # A reduced liblzma build may omit BT3.
    for nice in (48, 64):
        try:
            yield xz_wire(target, bt3_nice=nice)
        except lzma.LZMAError:
            break


def encode(target, best=False):
    wire = min(candidates(target, best), key=len)
    if lzma.decompress(wire[4:], memlimit=4 << 20) != target.data:
        raise ValueError("XZ01 round trip failed")
    return b"XZ01" + target.sha + hashlib.sha256(wire).digest() + wire


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--best", action="store_true",
                        help="try up to five LZMA2 settings offline and keep the smallest stream")
    args = parser.parse_args()
    image = Image.parse(args.target.read_bytes())
    sidecar = encode(image, best=args.best)
    if len(sidecar) - 68 >= len(image.data):
        raise SystemExit("No compression benefit. Use raw mode.")
    out = args.output_dir or args.target.parent
    out.mkdir(parents=True, exist_ok=True)
    path = out / (args.target.stem + ".fxz")
    if args.target.resolve() == path.resolve():
        raise SystemExit("Refusing to overwrite the input")
    path.write_bytes(sidecar)
    print(f"{path.name}  {len(image.data)} -> {len(sidecar)-68} wire bytes")


if __name__ == "__main__":
    main()
