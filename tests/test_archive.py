"""Offline checks for the factory layout and the downloadable OTA copy."""
import hashlib
import json
import sys
import tempfile
import unittest
import warnings
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import package_firmware as package
import verify_firmware as verify
from test_tools import fixture_image, partition_blob


def update_checksums(files):
    listing = "".join(f"{hashlib.sha256(files[k]).hexdigest()}  {k}\n"
                      for k in sorted(files) if k != "SHA256SUMS")
    files["SHA256SUMS"] = listing.encode()


def example_files():
    target = fixture_image()
    boot = bytearray(48)
    boot[0], boot[12], boot[23] = 0xe9, 5, 1
    boot.extend(hashlib.sha256(boot).digest())
    offsets = {"bootloader.bin": 0, "partition-table.bin": 0x8000, "fastota_demo.bin": 0x10000,
               "ota_data_initial.bin": 0x3f0000}
    layout = {"profile": "embedded", "chip": "esp32c3", "project": "fastota_demo",
              "flash_bytes": 4194304, "slot_bytes": 0x1f0000,
              "offsets": {name: hex(offset) for name, offset in offsets.items()}}
    files = {"factory/layout.json": json.dumps(layout).encode(), "factory/partition-table.bin": partition_blob(False),
             "factory/flash_args": "".join(f"0x{v:x} {k}\n" for k, v in offsets.items()).encode(),
             "factory/fastota_demo.bin": target, "factory/bootloader.bin": bytes(boot),
             "factory/ota_data_initial.bin": b"\xff" * 8192, "ota/fastota_demo.bin": target,
             "ota/fastota_demo.fxz": package.encode(package.Image.parse(target)),
             "LICENSE": b"test", "NOTICE.md": b"test", "READ-ME-FIRST.txt": b"test",
             "licenses/xz-embedded/COPYING": b"test"}
    for notice in package.IDF_NOTICES:
        files["licenses/esp-idf/" + notice] = b"test"
    update_checksums(files)
    return files


class ArchiveTests(unittest.TestCase):
    def test_offsets_and_contents_even_with_consistent_manifest(self):
        source = example_files()
        self.assertEqual(verify.verify(source)[0], "embedded")
        for name, data in [
            ("factory/flash_args", source["factory/flash_args"] + b"0x9000 bad-data.bin\n"),
            ("factory/partition-table.bin", partition_blob(True)),
            ("factory/bootloader.bin", bytes(80)),
            ("factory/ota_data_initial.bin", bytes(8192)),
            ("factory/fastota_demo.bin", bytes(512)),
            ("ota/fastota_demo.fxz", source["ota/fastota_demo.fxz"][:-1]),
            ("../other-file", b"unexpected"),
        ]:
            with self.subTest(name=name):
                files = dict(source)
                files[name] = data
                update_checksums(files)
                with self.assertRaises(ValueError):
                    verify.verify(files)

    def test_xmcd_cannot_be_relabelled(self):
        source = example_files()
        for field, val in (("profile", package.BULK_PROFILE), ("requires_jedec", "464016"),
                           ("project", package.BULK_PRODUCT)):
            files = dict(source)
            meta = json.loads(files["factory/layout.json"])
            meta[field] = val
            files["factory/layout.json"] = json.dumps(meta).encode()
            update_checksums(files)
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify.verify(files)

    def test_zip_and_duplicate_members(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "test.zip"
            with zipfile.ZipFile(path, "w") as z:
                for name, content in example_files().items():
                    z.writestr(name, content)
            self.assertEqual(verify.check_archive(path)[0], "embedded")
            with warnings.catch_warnings(), zipfile.ZipFile(path, "a") as z:
                warnings.simplefilter("ignore", UserWarning)
                z.writestr("factory/flash_args", "unexpected")
            with self.assertRaisesRegex(ValueError, "Duplicate"):
                verify.check_archive(path)
