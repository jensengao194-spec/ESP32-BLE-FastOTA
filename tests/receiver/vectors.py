"""Generate synthetic vectors for the mocked receiver. Never flash these."""
import hashlib
import os
import lzma
import random
import struct
import subprocess
import sys
import zlib
from pathlib import Path

exe, temp = sys.argv[1], Path(sys.argv[2])
rng = random.Random(3217)


def header():
    item = bytearray(288)
    item[:4] = b"\xe9\x01\0\x2f"
    item[12] = 5
    item[29] = 1
    item[32:36] = b"\x32\x54\xcd\xab"
    item[48:56] = b"test.app"
    item[80:92] = b"fastota_xmcd" if os.getenv("TEST_RV_BULK") == "1" else b"fastota_demo"
    return bytes(item)


def run(label, raw, payload, mode=10, mtu=229, expected=0, fault=0):
    (temp / "app").write_bytes(raw)
    (temp / "wire").write_bytes(payload)
    subprocess.run([exe, "1", str(mtu), temp / "app", temp / "wire", str(mode),
                    str(expected), str(fault), label], check=True, timeout=45)


def word(x):
    return struct.pack("<I", x)


def xz(raw, bits=21, check=lzma.CHECK_CRC32):
    return word(len(raw)) + lzma.compress(
        raw, check=check, filters=[{"id": lzma.FILTER_LZMA2, "dict_size": 1 << bits, "preset": 3}]
    )


if len(sys.argv) > 3 and sys.argv[3]:
    real = Path(sys.argv[3]).read_bytes()
    run("real application XZ01", real, xz(real))
    print("PASS real XZ01 digest", hashlib.sha256(real).hexdigest())

# Group dense tails only if no live suffix data would be erased.
edge = header() + bytes(110123)
for label in ("XZ blank suffix", "XZ preserve suffix", "XZ sparse edge"):
    run(label, edge, xz(edge))

# Far matches must read the programmed output. Include raw LZMA2 chunks,
# repeated matches, wrap boundaries and a short, unaligned tail.
tile = rng.randbytes(79781)
raw = header() + tile * 6 + rng.randbytes(8191) + tile + b"tail"
wire = xz(raw)
run("PE01 XZ", raw, wire)
run("PE01 blank", raw, wire)
run("PE01 handshake", raw, wire)
run("PE01 guard erase", raw, wire)
run("PE01 guard receive", raw, wire)
run("PE01 guard revoke", raw, wire)
run("PE01 partial", raw, wire)
run("PE01 cancel", raw, wire)
run("PE01 ZL", raw, word(len(raw)) + zlib.compress(raw), mode=6)
run("PE01 oversize", raw, wire)
run("PE01 mismatch", raw, wire, expected=-1)
run("PE01 erase error", raw, wire, expected=4, fault=4)
run("PE01 disconnect", raw, wire, expected=3, fault=5)
run("XZ host credits", raw, wire)
for size in [1, 16, 127, 229]:
    run("XZ01 fragmented", raw, wire, mtu=size)
run("XZ01 over FT01", raw, wire, mode=0x8A)
for bits in [12, 15, 16, 19, 20]:
    run("XZ01 window", raw, xz(raw, bits))
for label, bad in [
    ("truncated", wire[:-1]),
    ("tail", wire + b"!"),
    ("concatenated", wire + wire[4:]),
    ("bad CRC", wire[:-8] + bytes([wire[-8] ^ 32]) + wire[-7:]),
    ("wrong flags", xz(raw, check=lzma.CHECK_CRC64)),
    ("no check", xz(raw, check=lzma.CHECK_NONE)),
    ("oversized dict", xz(raw, 22)),
    ("wrong length", word(len(raw) - 2) + wire[4:]),
    ("long length", word(len(raw) + 1) + wire[4:]),
]:
    run(label, raw, bad, expected=-1)
for fi, err in enumerate([7, 7, 4, 4, 3, 4], 1):
    run("flash fault", raw, wire, expected=err, fault=fi)

# The fake running slot returns 0x5a for reads. Use mixed COPY, ADD and
# LITERAL, including a final COPY with no following byte.
raw = header() + bytes([0x5A]) * 65535 + b"hello" + bytes([0x5C]) * 888 + bytes([0x5A]) * 65535
base = b"\xab" * 32
prefix = word(len(raw)) + base
fmt = struct.Struct("<IH").pack
literal = fmt(0xFFFFFFFF, len(header())) + header()
patch = literal + fmt(0x80000001, 65535) + fmt(0xFFFFFFFF, 5) + b"hello"
patch += fmt(500, 888) + b"\x02" * 888 + fmt(0x80001ACE, 65535)
run("DP02 over FT01", raw, prefix + zlib.compress(patch), mode=0x88)
run("DP02 mapping fallback", raw, prefix + zlib.compress(patch), mode=8, fault=1)
for size in (1, 16, 229):
    run("DP02 terminal copy", raw, prefix + zlib.compress(patch), mode=8, mtu=size)
for label, bad in [
    ("zero count", literal + fmt(0x80000000, 0)),
    ("bad source", literal + fmt(0x801EFFFF, 2)),
    ("partial header", literal + b"\0"),
    ("partial literal", literal + fmt(0xFFFFFFFF, 44) + b"short"),
    ("too many records", literal + fmt(0x80000000, 1) * 8193),
    ("extra output", patch + fmt(0x80000000, 1)),
]:
    run(label, raw, prefix + zlib.compress(bad), mode=8, expected=-1)
run("DP01 rejects COPY", raw, prefix + zlib.compress(patch), mode=7, expected=-1)
run("wrong base", raw, word(len(raw)) + bytes(32) + zlib.compress(patch), mode=8, expected=6)


if os.getenv("TEST_RV_BULK") == "1":
    # Place the embedded digest across an 8 KiB write boundary.
    body = bytearray(header() + rng.randbytes(72 * 8192 - 16 - 288))
    body[23] = 1
    full = bytes(body) + hashlib.sha256(body).digest()
    compressed = xz(full)
    for case, error in [("valid", 0), ("damaged", 6), ("swapped", 5), ("read fault", 4),
                        ("canceled", 3), ("header", 5), ("bad write", 4), ("drop write", 3),
                        ("corrupt write", 4), ("short", 6), ("IDF reject", 6)]:
        run("PE01 bulk " + case, full, compressed, expected=error)
    run("PE01 bulk legacy finish", full, compressed, mode=0x8a, expected=2)
    for case, error in [("paired", 0), ("late finish", 0), ("truncated", 2), ("wrong tail", 2),
                        ("wrong board", 6), ("below threshold", 2), ("early finish", 2),
                        ("duplicate finish", 1), ("cancel finish", 3), ("disconnect finish", 3),
                        ("bad write", 4), ("corrupt write", 4), ("IDF reject", 6)]:
        run("PE01 bulk " + case, full, compressed, mode=0x8b, expected=error)
    run("PE01 bulk paired corrupt tail", full, compressed[:-1] + b"!", mode=0x8b, expected=-1)
    run("PE01 bulk guard allow", full, compressed, mode=0x8b)
    run("PE01 bulk guard activate", full, compressed, mode=0x8b, expected=10)
    medium = bytearray(full[:-32])
    medium[260000:] = bytes(len(medium)-260000)
    medium = bytes(medium) + hashlib.sha256(medium).digest()
    medium_wire = xz(medium)
    assert 128*1024 <= len(medium_wire) < 512*1024
    run("PE01 bulk medium", medium, medium_wire, mode=0x8c)
    run("PE01 bulk wait for DATA", full, compressed, mode=0x8b)
    run("PE01 bulk wait for DATA", medium, medium_wire, mode=0x8c)
    run("PE01 bulk wait for DATA revoke", medium, medium_wire, mode=0x8c, expected=11)
    run("PE01 bulk wait for DATA erase error", medium, medium_wire, mode=0x8c, expected=4, fault=4)
    run("PE01 bulk wait for DATA disconnect", medium, medium_wire, mode=0x8c, expected=3, fault=5)
    run("PE01 bulk duplicate finish", medium, medium_wire, mode=0x8c, expected=1)
    run("PE01 bulk disconnect finish", medium, medium_wire, mode=0x8c, expected=3)
    run("PE01 bulk truncated", medium, medium_wire, mode=0x8c, expected=2)
    run("PE01 bulk BF02 too large", full, compressed, mode=0x8c, expected=2)
    run("PE01 bulk BF02 too small", medium, medium_wire[:128*1024-1], mode=0x8c, expected=2)
    os.environ["TEST_DEBUGGER"] = "1"
    run("PE01 bulk debugger", full, compressed)
    run("PE01 bulk damaged", full, compressed, expected=5)
