"""Offline packing tests. Fixtures exercise both layouts and are not bootable."""
import hashlib
import lzma
import struct
import subprocess
import sys
import unittest
from unittest.mock import patch
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_firmware
import compress
import pack
import package_firmware as factory
from fastota.image import Capabilities, Image, sidecar, xz_sidecar
from fastota.sim import example


def partition_blob(dedicated):
    data = b"".join(struct.pack("<HBBII16sI", 0x50AA, tp, sub, off, length, name.encode(), 0)
                    for name, tp, sub, off, length in factory.layout(dedicated))
    record = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(data, usedforsecurity=False).digest()
    return (data + record).ljust(3072, b"\xff")


def fixture_image():
    data = bytearray(example("1.1"))
    data[3] = 0x2F
    data[-32:] = hashlib.sha256(data[:-32]).digest()
    return bytes(data)


class ToolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.old = Image.parse(example("1.0"))
        cls.new = Image.parse(fixture_image())
        cls.caps = Capabilities(cls.new.product, 0x1F0000, b"FT01", True, cls.old.data[-32:], True, True)

    def test_power_option_requires_opted_in_receiver(self):
        command = [sys.executable, str(Path(build_firmware.__file__))]
        for args in [("embedded",), ("embedded", "--xmc-d"), ("fbl", "--xmc-d"),
                     ("embedded", "--rv-bulk"), ("embedded", "--xmc-d", "--rv-bulk", "--signer-public", "bad")]:
            result = subprocess.run([*command, *args, "--rv-tx18"], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 2)
            self.assertIn("--rv-bulk requires" if "--rv-bulk" in args else "--rv-tx18 requires", result.stderr)
        defaults = build_firmware.merged_defaults(
            [build_firmware.ROOT / "firmware" / name for name in
             ("sdkconfig.defaults", "sdkconfig.xmc-d", "sdkconfig.rv-bulk")])
        self.assertNotIn("CONFIG_FASTOTA_RV_TX18=y", defaults)

    def test_grouped_checksum_requires_explicit_bulk(self):
        with self.assertRaisesRegex(ValueError, "RB01"):
            build_firmware.build("embedded", Path("."), grouped_checksum=True)
        with self.assertRaisesRegex(ValueError, "requires --rv-bulk"):
            factory.bundle(Path("."), "embedded", grouped_checksum=True)
        for command in ([build_firmware.__file__, "embedded", "--grouped-checksum"],
                        [build_firmware.__file__, "embedded", "--bench-group-checksum"],
                        [factory.__file__, "--grouped-checksum"]):
            result = subprocess.run([sys.executable, *command], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 2)
            self.assertIn("--grouped-checksum requires --rv-bulk", result.stderr)

    def test_layout_swap_and_corrupt_table(self):
        for test in (True, False):
            data = partition_blob(test)
            factory.table_check(data, test)
            with self.assertRaises(ValueError):
                factory.table_check(data, not test)
            for offset in (2, 100, len(factory.layout(test)) * 32 + 19, 2999):
                bad = bytearray(data)
                bad[offset] ^= 0x20
                with self.assertRaises(ValueError):
                    factory.table_check(bad, test)

    def test_project_and_slot_are_independent(self):
        app = self.new.data
        self.assertEqual(factory.check_app(app, "fastota_demo", len(app)), self.new)
        for name, size in (("fastota_app", len(app)), ("fastota_demo", len(app) - 1),
                           ("fastota_fbl", 0x60000)):
            with self.assertRaises(ValueError):
                factory.check_app(app, name, size)

    def test_delta_roundtrip(self):
        for compact in (False, True):
            blob = pack.build(self.old, self.new, compact, "linear")
            wire = sidecar(blob, self.new, self.caps)
            self.assertEqual(wire.name, "DP02" if compact else "DP01")
            self.assertLess(len(wire.data), 4096)
            with self.assertRaises(ValueError):
                sidecar(blob, self.new, replace(self.caps, base=bytes(32)))
            with self.assertRaises(ValueError):
                pack.build(self.old, replace(self.new, product="fastota_app"), compact)

    def test_xz_roundtrip(self):
        fast = compress.encode(self.new)
        best = compress.encode(self.new, best=True)
        self.assertLessEqual(len(best), len(fast))
        for fxz in (fast, best):
            self.assertEqual(xz_sidecar(fxz, self.new, self.caps).code, 10)
            with self.assertRaises(ValueError):
                xz_sidecar(fxz, self.old, self.caps)

    def test_offline_match_search(self):
        ordinary = compress.xz_wire(self.new)
        choices = list(compress.candidates(self.new, True))
        self.assertEqual(list(compress.candidates(self.new, False)), [ordinary])
        self.assertIn(len(choices), (3, 5))
        self.assertEqual(compress.encode(self.new, True)[68:], min(choices, key=len))
        for wire in choices:
            self.assertEqual(lzma.decompress(wire[4:], memlimit=4 << 20), self.new.data)
        with patch.object(compress, "xz_wire", side_effect=[*choices[:3], lzma.LZMAError()]):
            self.assertEqual(compress.encode(self.new, True)[68:], min(choices[:3], key=len))


if __name__ == "__main__":
    unittest.main()
