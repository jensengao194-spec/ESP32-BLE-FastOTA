"""Offline reference peripheral. Synthetic images are never sent to a radio."""

import asyncio
import random
import struct
from functools import reduce
from operator import xor

from .image import Image, decode_xz, digest, inflate, records, require


def example(version="1.1", product="fastota_demo"):
    data = bytearray(32)
    data[0:2] = b"\xe9\x01"
    data[12], data[23] = 5, 1
    segment = bytearray(256)
    segment[:4] = b"\x32\x54\xcd\xab"
    segment[16 : 16 + len(version)] = version.encode()
    name = product.encode("ascii")
    require(0 < len(name) < 32 and product.isprintable(), "Invalid simulated product")
    segment[48 : 48 + len(name)] = name
    segment += random.Random(42).randbytes(192 * 1024) + bytes(128 * 1024)
    struct.pack_into("<II", data, 24, 0x3C000020, len(segment))
    data.extend(segment)
    data.extend(bytes(15 - len(data) % 16))
    data.append(reduce(xor, segment, 0xEF))
    return bytes(data) + digest(data)


class Board:
    maximum = 244
    preerase = True
    preview = None
    connected = True
    window = 64
    capacity = 0x1F0000

    def __init__(self, delay=0, fast=True, base=None, xz=True, zlib=True):
        self.delay, self.fast, self.xz, self.zlib = delay, fast, xz, zlib
        self.base = example("1.0") if base is None else base
        self.product = Image.parse(self.base).product
        self.payload = 243
        self.state = self.total = self.sequence = 0
        self.buffer = bytearray()
        self.commands = []
        self.selected = None
        self.timer = None

    async def subscribe(self, callback):
        self.notify = callback

    def status(self):
        return struct.pack(
            "<BBBBIIIHBB",
            1,
            self.state,
            0,
            self.window,
            len(self.buffer),
            self.total,
            self.capacity,
            self.payload,
            0,
            0xC3,
        )

    async def read(self, n):
        if n == 4:
            return self.status()
        return {
            5: b"ZL01" if self.zlib else b"",
            6: b"DP01" + self.base[-32:],
            9: b"FT01\x06\0\x02\x02\xfb\0" if self.fast else b"",
            10: b"DP02",
            11: self.product.encode("ascii"),
            14: b"XZ01" if self.xz else b"",
            15: b"PE01" if self.preerase else b"",
        }[n]

    async def control(self, data):
        self.commands.append(data)
        if data == b"\x04":
            self.state = 0
        elif data == b"\x05":
            require(self.state == 6, "Premature reboot")
        elif self.state == 0:
            require(len(data) == 20 and bool(data[0] & 128) == self.fast, "Bad BEGIN")
            self.code = data[0] & 127
            require(self.code in (1, 6, 7, 8, 10), "Unsupported codec")
            require(self.code != 10 or self.xz, "XZ01 is not supported")
            self.total = int.from_bytes(data[1:5], "little")
            self.sha = data[5:]
            self.state = 1
        elif self.state == 1:
            if len(data) == 134 and self.preerase and self.code in (6, 10):
                self.preview = data[18:]
                data = data[:18]
            require(len(data) == 18 and data[0] == 2, "Bad hash command")
            self.sha += data[1:]
            self.state = 2
            self.notify(self.status())
            asyncio.get_running_loop().call_later(1.2 if self.delay else 0, self.authorize)
        else:
            require(
                self.state == 4 and data == b"\x03" and len(self.buffer) == self.total,
                "Premature commit",
            )
            self.state = 5
            self.notify(self.status())
            image = self.decode()
            if self.preview is not None:
                require(self.preview == struct.pack("<I", len(image)) + image[:112], "Bad PE01")
            parsed = Image.parse(image)
            require(parsed.product == self.product, "Simulated product mismatch")
            require(
                parsed.sha == self.sha and len(image) <= self.capacity,
                "Simulated readback failed",
            )
            self.selected = image
            self.state = 6
        self.notify(self.status())

    def authorize(self):
        if self.state == 2:
            self.state = 3
            self.notify(self.status())
            self.state = 4
            self.notify(self.status())

    async def wait_writable(self):
        pass

    async def write(self, packet):
        require(self.state == 4 and len(packet) <= self.maximum, "Invalid write")
        prefix = bytes([self.sequence % 256]) if self.fast else struct.pack("<I", len(self.buffer))
        require(packet.startswith(prefix), "Sequence mismatch")
        self.sequence += 1
        self.buffer.extend(packet[len(prefix) :])
        if self.delay:
            await asyncio.sleep(self.delay)
        if self.timer:
            self.timer.cancel()
        if self.sequence % min(8, self.window) == 0 or len(self.buffer) == self.total:
            self.notify(self.status())
        else:
            self.timer = asyncio.get_running_loop().call_later(0.006, self.notify, self.status())

    def decode(self):
        wire = bytes(self.buffer)
        if self.code == 1:
            return wire
        if self.code == 6:
            output = inflate(wire[4:], self.capacity)
            require(len(output) == int.from_bytes(wire[:4], "little"), "Wrong output length")
            return output
        if self.code == 10:
            return decode_xz(wire, int.from_bytes(wire[:4], "little"), self.sha, self.capacity, True)
        require(self.code in (7, 8) and wire[4:36] == self.base[-32:], "Wrong base")
        out = bytearray()
        for src, n, diff in records(wire, self.code == 8, len(self.base)):
            if src == 0xFFFFFFFF:
                out.extend(diff)
            elif not diff:
                out.extend(self.base[src : src + n])
            else:
                out.extend((a + b) & 255 for a, b in zip(self.base[src : src + n], diff))
        return bytes(out)
