#!/usr/bin/env python3
"""Create an exact 1,792 KiB table workload for the separate TEST loader."""
import argparse
import hashlib
import operator
import struct
from functools import reduce
from pathlib import Path

from images import Image, lookup

SIZE = 0x1C0000


def expand_application(template, data):
    parsed = Image.parse(template)
    if parsed.product != "fastota_app" or template[1] != 6:
        raise ValueError("Use the six-segment application paired with the dedicated loader")
    extra = SIZE - len(template)
    if extra < 0 or extra % 16 or len(data) < extra:
        raise ValueError("Insufficient room or input data")
    pos, parts = 24, []
    for _ in range(6):
        addr, n = struct.unpack_from("<II", template, pos)
        pos += 8
        parts.append((addr, template[pos:pos+n]))
        pos += n
    (da, ro), dram, iram, rtc, pad, (fa, code) = parts
    if (da, fa, pad[0]) != (0x3C010020, 0x42000020, 0):
        raise ValueError("Unrecognized address map")
    # Whole pages in DROM preserve the next mapped segment's low 16 bits.
    # The final IROM resource must stay entirely below the first DROM page.
    bulk = extra & ~65535
    if (fa & 0xFFFF) + len(code) + extra - bulk > 65536:
        raise ValueError("The IROM tail would overlap DROM")
    ro = ro[:16] + b"test-table-1792".ljust(32, b"\0") + ro[48:] + data[:bulk]
    payload = [(da, ro), dram, iram, rtc, pad, (fa, code + data[bulk:extra])]
    output, checksum = bytearray(template[:24]), 0xEF
    for addr, block in payload:
        if addr in (fa, da) and ((len(output) + 8) ^ addr) & 65535:
            raise ValueError("Misaligned mapped segment")
        output.extend(struct.pack("<II", addr, len(block)))
        output.extend(block)
        checksum = reduce(operator.xor, block, checksum)
    output.extend(bytes(15 - len(output) % 16))
    output.append(checksum)
    output.extend(hashlib.sha256(output).digest())
    if len(output) != SIZE:
        raise ValueError("Invalid result length")
    return Image.parse(bytes(output)).data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("application", type=Path)
    parser.add_argument("output", type=Path)
    opts = parser.parse_args()
    if opts.output.exists():
        parser.error("Choose a new output file")
    result = expand_application(opts.application.read_bytes(), lookup())
    with opts.output.open("xb") as dest:
        dest.write(result)
    print(opts.output, len(result), hashlib.sha256(result).hexdigest())
