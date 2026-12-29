#!/usr/bin/env python3
"""Make verified, layout-specific factory and BLE update bundles. Does no I/O to a board."""
import argparse
import hashlib
import json
import os
import struct
import sys
import zipfile
from pathlib import Path

from build_firmware import BULK_REQUIRED
from compress import Image, encode

BULK_PROFILE = "rv-bulk-xmc-d"
BULK_PRODUCT = "fastota_xmcd"
ROOT = Path(__file__).resolve().parents[1]
BASE = [("nvs", 1, 2, 0x9000, 0x6000), ("phy_init", 1, 1, 0xF000, 0x1000)]
STATE = ("otadata", 1, 0, 0x3F0000, 0x2000)
IDF_NOTICES = (
    "LICENSE", "components/esp_phy/lib/LICENSE", "components/esp_coex/lib/LICENSE",
    "components/bt/controller/lib_esp32c3_family/LICENSE",
    "components/bt/host/nimble/nimble/LICENSE", "components/bt/common/tinycrypt/LICENSE",
    "components/freertos/FreeRTOS-Kernel/LICENSE.md", "components/mbedtls/mbedtls/LICENSE",
    "components/mbedtls/mbedtls/tf-psa-crypto/LICENSE", "components/esp_libc/COPYING.picolibc",
    "components/esp_libc/COPYING.NEWLIB",
)


def require(condition, msg):
    if not condition:
        raise ValueError(msg)


def layout(dedicated):
    size = 0x1C0000 if dedicated else 0x1F0000
    parts = BASE + [("ota_0", 0, 16, 0x10000, size), ("ota_1", 0, 17, 0x10000 + size, size)]
    if dedicated:
        parts.append(("fbl", 0, 0x20, 0x390000, 0x60000))
    return parts + [STATE]


def table_check(data, dedicated):
    expected = layout(dedicated)
    require(len(data) in (3072, 4096), "Unexpected IDF partition table length")
    for index, entry in enumerate(expected):
        magic, tp, sub, start, size, name, flags = struct.unpack_from("<HBBII16sI", data, 32 * index)
        ident = name.partition(b"\0")[0].decode("ascii")
        require(magic == 0x50AA and not flags and (ident, tp, sub, start, size) == entry,
                f"Wrong partition {index}. Check embedded versus dedicated layout.")
    n = 32 * len(expected)
    # Verify IDF's own partition-table integrity record.
    require(data[n:n+16] == b"\xeb\xeb" + b"\xff" * 14 and
            data[n+16:n+32] == hashlib.md5(data[:n], usedforsecurity=False).digest() and
            not data[n+32:].strip(b"\xff"), "Invalid or extended partition table")


def check_app(data, product, capacity):
    image = Image.parse(data)
    require(image.product == product, f"Wrong project. Expected {product}.")
    require(data[3] >> 4 == 2 and len(data) <= capacity, "Incorrect flash size or image over capacity")
    return image


def bundle(outputs, profile, grouped_checksum=False):
    dedicated = profile == "fbl"
    root = outputs / profile
    bulk = profile == BULK_PROFILE
    require(not grouped_checksum or bulk, "Grouped checksum requires --rv-bulk")
    if grouped_checksum:
        root /= "grouped-checksum"
    if bulk:
        root = root / "embedded"
        if grouped_checksum:
            flags = (root / "CMakeCache.txt").read_text().splitlines()
            require(any(line.startswith("FASTOTA_BENCH_GROUP_CHECKSUM:") and line.endswith("=ON")
                        for line in flags), "Grouped checksum was not enabled in this build")
    app = outputs / "application" if dedicated else root
    table = (root / "partition_table/partition-table.bin").read_bytes()
    table_check(table, dedicated)
    require((app / "partition_table/partition-table.bin").read_bytes() == table, "Loader/app table mismatch")
    settings = (root / "profile.sdkconfig").read_text().splitlines()
    for key in ["CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y", "CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y"]:
        require(key in settings, f"Missing {key}")
    require(not {"CONFIG_FASTOTA_SIGNED_ENTRY=y", "CONFIG_FASTOTA_PREERASE_ON_HANDSHAKE=y",
                 "CONFIG_SPI_FLASH_FORCE_ENABLE_XMC_C_SUSPEND=y"}.intersection(settings),
            "Unsupported release settings")
    if bulk:
        boot_flags = (root / "bootloader/config/sdkconfig.h").read_text().splitlines()
        require({"#define CONFIG_SPI_FLASH_AUTO_SUSPEND 1",
                 "#define CONFIG_SPI_FLASH_AUTO_CHECK_SUSPEND_STATUS 1"}.issubset(boot_flags),
                "Missing XMC-D bootloader configuration")
        require(BULK_REQUIRED.issubset(settings) and "CONFIG_FASTOTA_PREERASE_ALL=y" not in settings,
                "Incorrect XMC-D bulk settings")
    else:
        require(not {"CONFIG_SPI_FLASH_AUTO_SUSPEND=y", "CONFIG_FASTOTA_RV_BULK=y"}.intersection(settings),
                "Hardware-specific build in generic bundle")
    require(("CONFIG_FASTOTA_DEDICATED=y" in settings) == dedicated, "Incorrect loader selection")
    if dedicated:
        for key in ["CONFIG_BOOTLOADER_APP_TEST=y", "CONFIG_BOOTLOADER_NUM_PIN_APP_TEST=3",
                    "CONFIG_BOOTLOADER_HOLD_TIME_GPIO=2", 'CONFIG_FASTOTA_TARGET_PROJECT="fastota_app"']:
            require(key in settings, f"Unexpected dedicated loader setting. Missing {key}")
    product = "fastota_app" if dedicated else "fastota_demo"
    if bulk:
        product = BULK_PRODUCT
    image = check_app((app / (product + ".bin")).read_bytes(), product, layout(dedicated)[2][-1])
    require(image.version.endswith("-rv-xmcd") == bulk, "Wrong firmware version for profile")
    tx18 = "CONFIG_FASTOTA_RV_TX18=y" in settings
    require(tx18 == image.version.endswith("-p18-rv-xmcd"), "Wrong RF profile for image")
    boot = (root / "bootloader/bootloader.bin").read_bytes()
    require(32 < len(boot) <= 0x8000 and boot[0] == 0xE9 and boot[12:14] == b"\5\0" and
            boot[23] == 1 and hashlib.sha256(boot[:-32]).digest() == boot[-32:], "Bad C3 bootloader")
    initial = (root / "ota_data_initial.bin").read_bytes()
    require(initial == b"\xff" * 0x2000, "Initial OTA data must be empty")
    files = {
        "bootloader.bin": (0, boot), "partition-table.bin": (0x8000, table),
        product + ".bin": (0x10000, image.data), "ota_data_initial.bin": (0x3F0000, initial),
    }
    if dedicated:
        loader = (root / "fastota_fbl.bin").read_bytes()
        check_app(loader, "fastota_fbl", 0x60000)
        files["fastota_fbl.bin"] = (0x390000, loader)
    content = {"factory/" + name: data for name, (_, data) in files.items()}
    args = "".join(f"0x{addr:x} {name}\n" for name, (addr, _) in
                   sorted(files.items(), key=lambda pair: pair[1][0]))
    content["factory/flash_args"] = args.encode()
    content["factory/layout.json"] = (json.dumps({
        "profile": profile, "chip": "esp32c3", "project": product,
        "flash_bytes": 4194304, "slot_bytes": layout(dedicated)[2][-1],
        **({"requires_jedec": "464016"} if bulk else {}),
        "offsets": {k: hex(v[0]) for k, v in files.items()},
    }, indent=2) + "\n").encode()
    content["ota/" + product + ".bin"] = image.data
    if profile != "minimal":
        content["ota/" + product + ".fxz"] = encode(image, best=True)
    content["READ-ME-FIRST.txt"] = (
        f"FastOTA / {profile} / 4 MiB ESP32-C3 / {product} / {image.version}\n"
        + ("XMC-D ONLY. Verify 4 MiB and JEDEC 46 40 16 on a qualified board BEFORE writing.\n"
           "Use this bundle's bootloader. Never send this app to a generic installation.\n"
           "仅限已验证的 4 MiB XMC-D，写入前核对 JEDEC 46 40 16，必须使用配套引导程序。\n"
           if bulk else "")
        + ("Preview with grouped image checksum in the application. Original ESP-IDF bootloader.\n"
           "本预览版在应用中分组计算镜像校验和，引导程序保留 ESP-IDF 原实现。\n"
           if grouped_checksum else "")
        + ("BF01 +18 dBm request. Check RF limits, antenna and supply before use.\n"
           "本包会为 BF01 反向连接请求 +18 dBm，使用前请核对天线、供电和当地射频限制。\n"
           if tx18 else "")
        + "The factory folder is for a blank development board only. Back up any existing contents.\n"
        "It replaces the bootloader, partition table, app and boot selection. Use only files from this profile.\n"
        "From factory/ with esptool v5: python -m esptool --chip esp32c3 -p PORT write-flash @flash_args\n"
        "For BLE updates, choose only the application .bin in ota/. Compression is automatic. A .fxz is optional.\n"
        + ("Enter the dedicated loader by holding GPIO3 low while resetting for 2 s, then release.\n"
           if dedicated else "After boot, hold GPIO9 low for 1.2 s and release to restart into the loader.\n"
           + ("Or type fbl and press Enter on the local USB Serial/JTAG console (115200).\n"
              if "CONFIG_FASTOTA_USB_COMMAND=y" in settings else ""))
        + "Keep GPIO9 released during reset. Compare the digest on a trusted console. Tap GPIO9 to approve.\n"
        "A trial must pass self-test. Five consecutive watchdog resets on a confirmed application\n"
        "trigger rollback to a validated slot if available. Keep wired recovery available.\n"
        "READY means selected. Wait for VALID on the USB console after restart.\n"
    ).encode()
    return content


def package(build_root, output, idf, rv_bulk=False, grouped_checksum=False):
    require(not grouped_checksum or rv_bulk, "Grouped checksum requires --rv-bulk")
    notices = {"LICENSE": (ROOT / "LICENSE").read_bytes(), "NOTICE.md": (ROOT / "NOTICE.md").read_bytes(),
               "licenses/xz-embedded/COPYING": (ROOT / "firmware/components/fastota/xz/COPYING").read_bytes()}
    for source in IDF_NOTICES:
        notices["licenses/esp-idf/" + source] = (idf / source).read_bytes()
    output.mkdir(parents=True, exist_ok=True)
    variants = (BULK_PROFILE,) if rv_bulk else ("embedded", "minimal", "fbl")
    for variant in variants:
        files = {**bundle(build_root, variant, grouped_checksum), **notices}
        manifest = "".join(f"{hashlib.sha256(v).hexdigest()}  {k}\n" for k, v in sorted(files.items()))
        files["SHA256SUMS"] = manifest.encode("utf-8")
        suffix = "-grouped" if grouped_checksum else ""
        dest = output / ("FastOTA-C3-" + variant + suffix + ".zip")
        with zipfile.ZipFile(dest, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            for name, payload in sorted(files.items()):
                archive.writestr(name, payload)
        with zipfile.ZipFile(dest, "r") as archive:
            require(archive.testzip() is None and all(archive.read(k) == v for k, v in files.items()),
                    "Package readback failed")
        print(dest.name, dest.stat().st_size, "bytes", len(files), "files", flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build-root", type=Path, default=ROOT / "build")
    p.add_argument("--output", type=Path, default=ROOT / "dist")
    p.add_argument("--rv-bulk", action="store_true", help="package only the qualified XMC-D preview")
    p.add_argument("--grouped-checksum", action="store_true", help="package the isolated --rv-bulk verifier build")
    args = p.parse_args()
    if args.grouped_checksum and not args.rv_bulk:
        p.error("--grouped-checksum requires --rv-bulk")
    if not os.getenv("IDF_PATH"):
        sys.exit("Activate ESP-IDF v6.0.2 so the correct third-party licenses can be included.")
    package(args.build_root, args.output, Path(os.environ["IDF_PATH"]), args.rv_bulk, args.grouped_checksum)
