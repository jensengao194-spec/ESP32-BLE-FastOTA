#!/usr/bin/env python3
"""Check a downloaded FastOTA factory/OTA archive offline without extracting it."""
import argparse
import hashlib
import json
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "clients" / "desktop"))
from fastota.image import decode_xz
from package_firmware import BULK_PRODUCT, BULK_PROFILE, IDF_NOTICES, check_app, layout, require, table_check


def verify(files):
    meta = json.loads(files["factory/layout.json"])
    require(isinstance(meta, dict), "Bad layout")
    profile = meta.get("profile")
    require(profile in ("embedded", "minimal", "fbl", BULK_PROFILE), "Unknown profile")
    standalone = profile == "fbl"
    name = "fastota_app" if standalone else "fastota_demo"
    if profile == BULK_PROFILE:
        name = BULK_PRODUCT
        require(b"JEDEC 46 40 16" in files["READ-ME-FIRST.txt"], "Missing XMC-D warning")
    capacity = layout(standalone)[2][-1]
    offsets = {"bootloader.bin": 0, "partition-table.bin": 0x8000, name + ".bin": 0x10000,
               "ota_data_initial.bin": 0x3f0000}
    if standalone:
        offsets["fastota_fbl.bin"] = 0x390000
    expected = {"profile": profile, "chip": "esp32c3", "project": name,
                "flash_bytes": 0x400000, "slot_bytes": capacity,
                "offsets": {key: hex(value) for key, value in offsets.items()}}
    if profile == BULK_PROFILE:
        expected["requires_jedec"] = "464016"
    require(meta == expected, "Layout does not match profile")
    members = {"factory/" + path for path in offsets}
    members.update({"factory/flash_args", "factory/layout.json", "ota/" + name + ".bin",
                    "LICENSE", "NOTICE.md", "READ-ME-FIRST.txt", "licenses/xz-embedded/COPYING"})
    members.update("licenses/esp-idf/" + path for path in IDF_NOTICES)
    if profile != "minimal":
        members.add("ota/" + name + ".fxz")
    require(set(files) == members | {"SHA256SUMS"}, "Unexpected or missing archive members")
    listing = "".join(f"{hashlib.sha256(files[k]).hexdigest()}  {k}\n" for k in sorted(members))
    require(files["SHA256SUMS"] == listing.encode(), "Internal manifest mismatch")
    args = "".join(f"0x{v:x} {k}\n" for k, v in sorted(offsets.items(), key=lambda pair: pair[1]))
    require(files["factory/flash_args"] == args.encode(), "Unsafe factory offsets or arguments")
    table_check(files["factory/partition-table.bin"], standalone)
    require(files["factory/ota_data_initial.bin"] == b"\xff" * 8192, "Initial boot selection must be blank")
    boot = files["factory/bootloader.bin"]
    require(32 < len(boot) <= 0x8000 and boot[0] == 0xe9 and boot[12:14] == b"\x05\0" and
            boot[23] == 1 and hashlib.sha256(boot[:-32]).digest() == boot[-32:], "Invalid C3 bootloader")
    if standalone:
        check_app(files["factory/fastota_fbl.bin"], "fastota_fbl", 0x60000)
    image = check_app(files["ota/" + name + ".bin"], name, capacity)
    require(image.version.endswith("-rv-xmcd") == (profile == BULK_PROFILE), "Wrong firmware version")
    require(image.data == files["factory/" + name + ".bin"], "Factory and OTA applications differ")
    if profile != "minimal":
        side = files["ota/" + name + ".fxz"]
        require(side[:4] == b"XZ01" and side[4:36] == image.sha and
                side[36:68] == hashlib.sha256(side[68:]).digest(), "XZ01 sidecar mismatch")
        decode_xz(side[68:], len(image.data), image.sha, capacity)
    return profile, image


def check_archive(path):
    require(path.stat().st_size <= 12 * 1024 * 1024, "Unexpected archive size")
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        require(0 < len(entries) <= 40 and sum(x.file_size for x in entries) <= 12 * 1024 * 1024,
                "Unexpected expanded size or member count")
        require(len(set(archive.namelist())) == len(entries), "Duplicate archive member")
        return verify({item.filename: archive.read(item) for item in entries})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="+")
    opts = parser.parse_args()
    for path in opts.archive:
        try:
            profile, image = check_archive(path)
        except (ValueError, KeyError, OSError, zipfile.BadZipFile, RuntimeError) as error:
            parser.error(f"{path.name}: {error}")
        print(f"{path.name}  {profile}  {image.product}  {len(image.data)} B  {image.sha.hex()[:16].upper()}")
