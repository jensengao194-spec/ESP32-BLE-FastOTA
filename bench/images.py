#!/usr/bin/env python3
"""Make exact-size, bootable stress images from a FastOTA demo build.

These synthetic workloads are not product firmware. Only the demo template
executes. The extra bytes occupy an image segment and are covered by both
ESP image checks. No copy of the target application is embedded in the data.
"""
import argparse
import hashlib
import operator
import random
import struct
import sys
from functools import reduce
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "clients" / "desktop"))
from fastota.image import Image


def archive_members(archive):
    """Read normal GNU ar members in archive order, ignoring names and paths."""
    with archive.open("rb") as f:
        if f.read(8) != b"!<arch>\n":
            raise ValueError("Expected a regular toolchain archive")
        while h := f.read(60):
            if len(h) != 60 or h[58:] != b"`\n":
                raise ValueError("Invalid archive header")
            size = int(h[48:58])
            entry = f.read(size)
            if size % 2:
                f.read(1)
            if len(entry) != size:
                raise ValueError("Truncated archive")
            yield entry


def text_sections(obj):
    if obj[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", obj, 18)[0] != 243:
        return
    start = struct.unpack_from("<I", obj, 32)[0]
    size, count = struct.unpack_from("<HH", obj, 46)
    for j in range(count):
        _, kind, flags, _, pos, length = struct.unpack_from("<6I", obj, start + j * size)
        if kind == 1 and flags & 6 == 6 and length >= 8:
            if pos + length > len(obj):
                raise ValueError("ELF section exceeds member")
            yield obj[pos:pos + length]


def code(archives, size):
    # RISC-V executable sections only, no symbol tables, debug info or
    # linked application. Deduplicate identical sections before concatenating.
    seen, out = set(), bytearray()
    for archive in archives:
        for obj in archive_members(archive):
            for section in text_sections(obj):
                if section not in seen and any(section):
                    seen.add(section)
                    out.extend(section)
                    if len(out) >= size:
                        return bytes(out[:size])
    raise ValueError(f"Only {len(out)} unique code bytes, supply more RV32 .a archives")


def lookup():
    # Several RGB565-to-grayscale conversion profiles. A deliberately
    # high-redundancy workload with nonconstant pixels, not a typical binary.
    data = bytearray()
    for r in (25, 27, 29, 30, 31, 33):
        for g in (54, 56, 58, 60, 62):
            for rgb in range(65536):
                red = (rgb >> 11) * 255 // 31
                green = ((rgb >> 5) & 63) * 255 // 63
                blue = (rgb & 31) * 255 // 31
                data.append((r * red + g * green + (100 - r - g) * blue + 50) // 100)
    return bytes(data)


def expand(template, size, content, version):
    image = Image.parse(template)
    if image.product != "fastota_demo" or template[1] != 6:
        raise ValueError("Use the six-segment ESP-IDF C3 embedded demo build")
    extra = size - len(template)
    if extra < 0 or extra % 16 or extra > len(content):
        raise ValueError("Unsupported target size or insufficient data")
    pos, segments = 24, []
    for _ in range(6):
        addr, n = struct.unpack_from("<II", template, pos)
        pos += 8
        segments.append((addr, template[pos:pos+n]))
        pos += n
    (da, ro), dram, (ia, first), (fa, text), (ia2, second), rtc = segments
    if da >> 24 != 0x3C or fa >> 24 != 0x42 or ia >> 24 != 0x40 or ia + len(first) != ia2:
        raise ValueError("Unrecognized C3 memory map")
    iram = first + second
    # Preserve the low 16 bits of both flash mappings. The existing contiguous
    # IRAM sections may be split at another 4-byte boundary. If the split
    # does not fit, place a small resource tail after the linked IROM bytes.
    for tail in range(0, min(extra, 65536) + 1, 4):
        k = (len(first) - extra + tail) % 65536
        if 0 < k < len(iram) and k % 4 == 0:
            break
    else:
        raise ValueError("No legal IRAM split")
    if ((fa + len(text) + tail + 65535) & 0x7F0000) > (da & 0x7F0000):
        raise ValueError("IROM and DROM page ranges overlap")
    name = version.encode("ascii")
    if not 1 <= len(name) < 32:
        raise ValueError("Expected a version of 1..31 characters")
    ro = ro[:16] + name.ljust(32, b"\0") + ro[48:] + content[:extra-tail]
    text += content[extra-tail:extra]
    parts = [(da, ro), dram, (ia, iram[:k]), (fa, text), (ia+k, iram[k:]), rtc]
    output, checksum = bytearray(template[:24]), 0xEF
    for addr, data in parts:
        if addr in (fa, da) and ((len(output) + 8) ^ addr) & 65535:
            raise ValueError("Invalid MMU alignment")
        output.extend(struct.pack("<II", addr, len(data)))
        output.extend(data)
        checksum = reduce(operator.xor, data, checksum)
    output.extend(bytes(15-len(output) % 16))
    output.append(checksum)
    output.extend(hashlib.sha256(output).digest())
    if len(output) != size:
        raise ValueError("Wrong result length")
    Image.parse(output)
    return bytes(output)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("template", type=Path)
    ap.add_argument("--archive", type=Path, action="append", default=[])
    ap.add_argument("--out", required=True, type=Path)
    args = ap.parse_args()
    template = args.template.read_bytes()
    args.out.mkdir(parents=True, exist_ok=True)
    rng = random.Random(235621)
    corpora = {"entropy": rng.randbytes(1800000), "lookup": lookup()}
    if args.archive:
        sample = code(args.archive, 1700000)
        updated = bytearray(sample)
        for pos in range(0, 1400000, 71285):
            updated[pos:pos+128] = rng.randbytes(128)
        corpora.update({"code": sample, "update": bytes(updated)})
    for kib in (1894, 1984):
        for label, content in corpora.items():
            data = expand(template, kib * 1024, content, f"test-{label}-{kib}")
            path = args.out / f"{label}-{kib}.bin"
            if path.resolve() == args.template.resolve():
                raise ValueError("Output would overwrite the template")
            path.write_bytes(data)
            print(path.name, len(data), hashlib.sha256(data).hexdigest())


if __name__ == "__main__":
    main()
