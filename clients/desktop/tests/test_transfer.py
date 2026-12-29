import asyncio
import lzma
import struct
import tempfile
import unittest
import zlib
from dataclasses import replace
from pathlib import Path
from unittest.mock import patch as mock_patch

from fastota.engine import Session, Status
from fastota.image import (
    Capabilities,
    Image,
    choose,
    decode_xz,
    digest,
    records,
    sidecar,
    xz_sidecar,
    xz_wire,
)
from fastota.sim import Board, example
from fastota.transport import Native, connect, discover, uuid

TARGET = Image.parse(example())
BASE = example("1.0")
CAPS = Capabilities("fastota_demo", 0x1F0000, b"FT01", True, BASE[-32:], True)


def fxz(wire=None, tag=b"XZ01", target=TARGET):
    wire = xz_wire(target) if wire is None else wire
    return tag + target.sha + digest(wire) + wire


def patch(compact):
    raw = bytearray()
    target = TARGET.data
    # Include literal, additive and (DP02 only) exact COPY records.
    raw.extend(struct.pack("<IH", 0xFFFFFFFF, 32) + target[:32])
    for pos in range(32, len(target), 65535):
        old, new = BASE[pos : pos + 65535], target[pos : pos + 65535]
        if compact and old == new:
            raw.extend(struct.pack("<IH", pos | 0x80000000, len(new)))
        else:
            raw.extend(struct.pack("<IH", pos, len(new)))
            raw.extend((b - a) & 255 for a, b in zip(old, new))
    wire = struct.pack("<I", len(target)) + BASE[-32:] + zlib.compress(raw)
    return (b"DP02" if compact else b"DP01") + TARGET.sha + digest(wire) + wire


class Formats(unittest.TestCase):
    def test_image_rejects_corruption(self):
        for offset in [0, 1, 12, 23, 28, 32, 48, 80, -33, -1]:
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                data = bytearray(TARGET.data)
                data[offset] ^= 255
                Image.parse(bytes(data))
        for data in (TARGET.data[:-1], TARGET.data + b"\0", bytes(12)):
            with self.assertRaises(ValueError):
                Image.parse(data)

    def test_device_identity(self):
        for caps in (replace(CAPS, capacity=2), replace(CAPS, product="wrong")):
            with self.assertRaises(ValueError):
                choose(TARGET, caps)
        for status in (bytes(20), Board().status()[:-1], Board().status()[:-1] + b"\x03"):
            with self.assertRaises(ValueError):
                Status.parse(status)

    def test_no_wrong_delta(self):
        blob = patch(True)
        for caps in (
            replace(CAPS, base=CAPS.base[:31] + bytes([CAPS.base[-1] ^ 1])),
            replace(CAPS, compact=False),
            replace(CAPS, base=b""),
        ):
            with self.assertRaises(ValueError):
                sidecar(blob, TARGET, caps)
        for index in (0, 4, 36, 68, -1):
            invalid = bytearray(blob)
            invalid[index] ^= 1
            with self.assertRaises(ValueError):
                sidecar(invalid, TARGET, CAPS)

    def test_malformed_records(self):
        for raw in (
            b"",
            b"\0",
            struct.pack("<IH", 0, 0),
            struct.pack("<IH", 0, 1),
            struct.pack("<IH", 0x80000002, 1),
            struct.pack("<IH", 0x80000000, 2),
        ):
            wire = struct.pack("<I", 1) + bytes(32) + zlib.compress(raw)
            with self.assertRaises(ValueError):
                list(records(wire, True, 1))
        for stream in (
            zlib.compress(bytes(100000)),
            zlib.compress(b"") + b"x",
            zlib.compress(b"a")[:-1],
        ):
            with self.assertRaises(ValueError):
                list(records(struct.pack("<I", 1) + bytes(32) + stream, True, 1))
        with self.assertRaises(ValueError):
            list(
                records(
                    struct.pack("<I", 8193)
                    + bytes(32)
                    + zlib.compress(struct.pack("<IH", 0x80000000, 1) * 8193),
                    True,
                    1,
                )
            )

    def test_auto_fallback(self):
        warnings = []
        self.assertEqual(choose(TARGET, CAPS, "auto", ["missing.dp"], warnings.append).code, 6)
        self.assertEqual(len(warnings), 1)
        self.assertEqual(choose(TARGET, replace(CAPS, zlib=False)).code, 1)
        with self.assertRaises(ValueError):
            choose(TARGET, CAPS, "delta")

    def test_xz_sidecar_and_bounded_container_validation(self):
        blob = fxz()
        wire = blob[68:]
        selected = xz_sidecar(blob, TARGET, replace(CAPS, xz=True))
        self.assertEqual((selected.code, selected.name, selected.data), (10, "XZ01", wire))
        self.assertEqual(
            decode_xz(wire, len(TARGET.data), TARGET.sha, CAPS.capacity, collect=True),
            TARGET.data,
        )

        invalid = (
            fxz(tag=b"BAD!"),
            b"XZ01" + bytes(64) + wire,
            fxz(wire[:-1]),
            fxz(wire + b"trailing"),
            fxz((len(TARGET.data) + 1).to_bytes(4, "little") + wire[4:]),
        )
        corrupted = bytearray(wire)
        corrupted[4 + 30] ^= 1
        invalid += (fxz(bytes(corrupted)),)
        for sidecar_blob in invalid:
            with self.subTest(sidecar_length=len(sidecar_blob)), self.assertRaises(ValueError):
                xz_sidecar(sidecar_blob, TARGET, replace(CAPS, xz=True))

        with self.assertRaisesRegex(ValueError, "does not support"):
            xz_sidecar(blob, TARGET, CAPS)

    def test_xz_rejects_non_crc32_large_dict_filters_and_extra_streams(self):
        base = {"id": lzma.FILTER_LZMA2, "preset": 6, "dict_size": 2 * 1024 * 1024}
        streams = (
            lzma.compress(TARGET.data, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64, filters=[base]),
            lzma.compress(
                TARGET.data,
                format=lzma.FORMAT_XZ,
                check=lzma.CHECK_CRC32,
                filters=[{"id": lzma.FILTER_LZMA2, "preset": 6, "dict_size": 4 * 1024 * 1024}],
            ),
            lzma.compress(
                TARGET.data,
                format=lzma.FORMAT_XZ,
                check=lzma.CHECK_CRC32,
                filters=[{"id": lzma.FILTER_X86}, base],
            ),
        )
        for stream in streams:
            bad_wire = len(TARGET.data).to_bytes(4, "little") + stream
            with self.subTest(stream_length=len(stream)), self.assertRaises(ValueError):
                xz_sidecar(fxz(bad_wire), TARGET, replace(CAPS, xz=True))

        oversized = lzma.compress(
            TARGET.data + b"x",
            format=lzma.FORMAT_XZ,
            check=lzma.CHECK_CRC32,
            filters=[base],
        )
        bad_wire = len(TARGET.data).to_bytes(4, "little") + oversized
        with self.assertRaises(ValueError):
            xz_sidecar(fxz(bad_wire), TARGET, replace(CAPS, xz=True))

        wire = xz_wire(TARGET)
        joined = wire[:4] + wire[4:] + wire[4:]
        with self.assertRaises(ValueError):
            xz_sidecar(fxz(joined), TARGET, replace(CAPS, xz=True))

    def test_auto_compares_large_deltas_and_rejects_oversized_zlib(self):
        tiny = replace(TARGET, data=bytes(range(128)))
        with self.assertRaisesRegex(ValueError, "exceeds application slot"):
            choose(tiny, replace(CAPS, capacity=128), "zlib")
        raw = bytearray()
        for at in range(0, len(TARGET.data), 64):
            block = TARGET.data[at : at + 64]
            raw += struct.pack("<IH", 0xFFFFFFFF, len(block)) + block
        wire = struct.pack("<I", len(TARGET.data)) + BASE[-32:] + zlib.compress(raw, 1)
        self.assertLess(len(wire), len(TARGET.data))
        self.assertGreater(len(wire), len(choose(TARGET, CAPS, "full").data))
        with tempfile.TemporaryDirectory() as directory:
            large = Path(directory) / "large.dp2"
            large.write_bytes(b"DP02" + TARGET.sha + digest(wire) + wire)
            self.assertEqual(choose(TARGET, CAPS, "delta", [large]).code, 8)
            self.assertEqual(choose(TARGET, CAPS, "auto", [large]).code, 6)

    def test_xz_fallback_selection_and_delta_short_circuit(self):
        self.assertEqual(choose(TARGET, CAPS, "zlib").code, 6)
        with self.assertRaisesRegex(ValueError, "does not support"):
            choose(TARGET, replace(CAPS, zlib=False), "zlib")
        no_xz = choose(TARGET, replace(CAPS, xz=False), "full")
        self.assertNotEqual(no_xz.code, 10)

        with tempfile.TemporaryDirectory() as directory:
            delta_path = Path(directory) / "small.dp2"
            delta_path.write_bytes(patch(True))
            xz_path = Path(directory) / "prepared.fxz"
            xz_path.write_bytes(fxz())
            with mock_patch("fastota.image.lzma.compress", side_effect=AssertionError("compressed full image")):
                chosen = choose(
                    TARGET,
                    replace(CAPS, xz=True),
                    "auto",
                    [delta_path],
                    xz_paths=[xz_path],
                )
            self.assertEqual(chosen.code, 8)

            with mock_patch("fastota.image.lzma.compress", side_effect=AssertionError("recompressed sidecar")):
                chosen = choose(
                    TARGET, replace(CAPS, xz=True, zlib=False), "full", xz_paths=[xz_path]
                )
            self.assertEqual(chosen.code, 10)


class Transfers(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.events = {}

    def session(self, port, cancel=lambda: False):
        return Session(port, lambda key, **d: self.events.update({key: d}), cancel)

    async def test_offline(self):
        self.assertEqual((await discover(True))[0][1], "SIM-01")
        async with connect("SIM-01", True) as port:
            self.assertIsInstance(port, Board)

    async def test_simulator_identifies_receiver_from_running_image(self):
        base = example("1.0", product="fastota_xmcd")
        target = Image.parse(example("1.1", product="fastota_xmcd"))
        board = Board(base=base)
        self.assertEqual(await board.read(11), b"fastota_xmcd")
        await self.session(board).run(target, "full")
        self.assertEqual(board.selected, target.data)
        for source, other in ((base, TARGET), (BASE, target)):
            board = Board(base=source)
            with self.assertRaisesRegex(ValueError, "Product mismatch"):
                await self.session(board).run(other, "full")
            self.assertIsNone(board.selected)
            self.assertFalse(board.commands)

    async def test_full_and_legacy(self):
        for fast, mode, code in ((True, "raw", 129), (False, "full", 6)):
            board = Board(fast=fast, xz=fast)
            board.maximum = 186
            await self.session(board).run(TARGET, mode, reboot=True)
            self.assertEqual(board.commands[0][0], code)
            self.assertEqual(board.commands[-2:], [b"\x03", b"\x05"])
            self.assertEqual(board.selected, TARGET.data)
            self.assertGreater(board.sequence, 256)
            self.assertEqual(self.events["receive"]["payload"], 185 if fast else 182)
            self.assertEqual(self.events["receive"]["window"], 64 if fast else 32)
            self.assertGreaterEqual(
                self.events["ready"]["begin_ready_s"], self.events["ready"]["receive_ready_s"]
            )

    async def test_prepare_erase_negotiation(self):
        for supported, limit, size in [(True, 244, 134), (True, 133, 18), (False, 244, 18)]:
            board = Board(zlib=False)
            board.preerase, board.maximum = supported, limit
            await self.session(board).run(TARGET, "full")
            self.assertEqual(len(board.commands[1]), size)
            self.assertEqual(board.selected, TARGET.data)

    async def test_simulated_xz01(self):
        board = Board(zlib=False)
        await self.session(board).run(TARGET, "full")
        self.assertEqual(board.code, 10)
        self.assertEqual(board.selected, TARGET.data)

    async def test_xz_capability_fallback(self):
        board = Board(xz=False)
        await self.session(board).run(TARGET, "full")
        self.assertNotEqual(board.code, 10)
        self.assertEqual(board.selected, TARGET.data)

    async def test_both_deltas(self):
        with tempfile.TemporaryDirectory() as directory:
            for compact in (True, False):
                path = Path(directory) / "sample.dp"
                path.write_bytes(patch(compact))
                board = Board()
                await self.session(board).run(TARGET, "auto", [path])
                self.assertEqual(board.buffer, path.read_bytes()[68:])
                self.assertEqual(board.selected, TARGET.data)
                self.assertEqual(board.code, 8 if compact else 7)

    async def test_status_poll_and_delayed_ack(self):
        class Delayed(Board):
            dropped = False

            async def subscribe(self, callback):
                def notify(raw):
                    ack = Status.parse(raw).ack
                    if ack == self.total and ack and self.state == 4:
                        self.dropped = True
                        return
                    callback(raw)
                    if ack and self.state == 4:
                        callback(raw[:4] + bytes(4) + raw[8:])

                self.notify = notify

        board = Delayed()
        await self.session(board).run(TARGET)
        self.assertTrue(board.dropped)
        self.assertEqual(board.selected, TARGET.data)

    async def test_no_retry_or_false_success(self):
        for fault in ("ack", "disconnect", "write", "error"):

            class Broken(Board):
                async def write(self, packet, fault=fault):
                    await super().write(packet)
                    if fault == "ack":
                        self.notify(self.status()[:4] + struct.pack("<I", 999) + self.status()[8:])
                    elif fault == "disconnect":
                        self.connected = False
                    elif fault == "error":
                        self.notify(b"\x01\x07\x04" + self.status()[3:])
                    else:
                        raise OSError("uncertain write")

            board = Broken()
            with self.assertRaises((ValueError, OSError, RuntimeError)):
                await self.session(board).run(TARGET)
            self.assertEqual(board.sequence, 1)
            self.assertNotIn("ready", self.events)
            self.assertNotIn(b"\x03", board.commands)
            if board.connected:
                self.assertEqual(board.commands[-1], b"\x04")

    async def test_disconnect_after_commit(self):
        class Lost(Board):
            async def control(self, data):
                await super().control(data)
                if data == b"\x03":
                    self.connected = False

        board = Lost()
        with self.assertRaises(ConnectionError):
            await self.session(board).run(TARGET)
        self.assertNotIn("ready", self.events)
        self.assertEqual(board.commands[-1], b"\x03")

    async def test_cancel_then_new_session(self):
        board = Board()
        with self.assertRaises(asyncio.CancelledError):
            await self.session(board, lambda: board.sequence > 5).run(TARGET)
        self.assertEqual(board.commands[-1], b"\x04")
        self.assertIsNone(board.selected)
        fresh = Board()
        await self.session(fresh).run(TARGET)
        self.assertEqual(fresh.selected, TARGET.data)

    async def test_no_credit_during_os_backpressure(self):
        class Early(Board):
            async def wait_writable(self):
                self.notify(self.status()[:4] + struct.pack("<I", 1) + self.status()[8:])

        board = Early()
        with self.assertRaisesRegex(ValueError, "ACK beyond"):
            await self.session(board).run(TARGET)
        self.assertEqual(board.sequence, 0)

    async def test_pressure(self):
        class Client:
            is_connected = True

            def __init__(self):
                self.writes = []

            async def write_gatt_char(self, char, packet, response):
                self.writes.append((char, packet, response))

        port = Native.__new__(Native)
        port.client, port.data, port.response = Client(), uuid(3), False
        ready = iter([False, False, True])
        port.can_send = lambda: next(ready)
        await port.wait_writable()
        await port.write(b"test")
        self.assertEqual(port.client.writes, [(uuid(3), b"test", False)])

        port.response_supported = True
        port.can_send = lambda: False
        started = asyncio.get_running_loop().time()
        self.assertFalse(await port.wait_writable())
        self.assertGreaterEqual(asyncio.get_running_loop().time() - started, 0.17)
        await port.write_response(b"response")
        self.assertEqual(port.client.writes[-1], (uuid(3), b"response", True))

    async def test_stuck_backpressure_uses_bounded_response_writes(self):
        class Backpressured(Board):
            response_supported = True

            def __init__(self, writable_packets):
                super().__init__()
                self.writable_packets = writable_packets
                self.response_writes = 0
                self.last_read_ack = 0
                self.poll_sequence = 0
                self.max_unpolled_writes = 0
                self.drained_on_recovery = None

            async def subscribe(self, callback):
                def notify(raw):
                    status = Status.parse(raw)
                    if status.state == 4 and status.ack:
                        return
                    callback(raw)

                self.notify = notify

            async def read(self, n):
                data = await super().read(n)
                if n == 4:
                    self.last_read_ack = Status.parse(data).ack
                    self.poll_sequence = self.sequence
                return data

            async def wait_writable(self):
                return self.sequence < self.writable_packets

            def write_without_response_ready(self):
                return self.sequence < self.writable_packets

            async def write_response(self, packet):
                if not self.response_writes:
                    self.drained_on_recovery = self.last_read_ack == len(self.buffer)
                self.response_writes += 1
                self.max_unpolled_writes = max(
                    self.max_unpolled_writes, self.sequence - self.poll_sequence + 1
                )
                await self.write(packet)

        for initial_writes in (0, 6):
            board = Backpressured(initial_writes)
            board.payload = 1024
            board.maximum = 1025
            await self.session(board).run(TARGET, "raw")
            self.assertEqual(board.selected, TARGET.data)
            self.assertGreater(board.response_writes, 1)
            self.assertTrue(board.drained_on_recovery)
            self.assertLessEqual(board.max_unpolled_writes, board.window)
