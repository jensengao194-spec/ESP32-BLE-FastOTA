#!/usr/bin/env python3
"""Build one FastOTA firmware profile with the ESP-IDF environment activated."""
import argparse
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def merged_defaults(paths):
    # Merge by key. Do not rely on version-dependent precedence between
    # sdkconfig.defaults files, or on an existing user's sdkconfig.
    values = {}
    for path in paths:
        for line in path.read_text().splitlines():
            if re.match(r"^CONFIG_[A-Za-z0-9_]+=", line):
                values[line.partition("=")[0]] = line
    return "\n".join(values.values()) + "\n"


BULK_REQUIRED = {
    "CONFIG_FASTOTA_RV_BULK=y", "CONFIG_FASTOTA_RV_AUTO_CHANNELS=y", "CONFIG_SPI_FLASH_AUTO_CHECK_SUSPEND_STATUS=y",
    "CONFIG_SPI_FLASH_AUTO_SUSPEND=y", "CONFIG_SPI_FLASH_SUSPEND_TSUS_VAL_US=50",
    "CONFIG_COMPILER_OPTIMIZATION_PERF=y", "CONFIG_MBEDTLS_COMPILER_OPTIMIZATION_PERF=y",
    "CONFIG_BT_NIMBLE_MSYS_1_BLOCK_COUNT=50", "CONFIG_BT_NIMBLE_TRANSPORT_ACL_FROM_LL_COUNT=50",
    "CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=498", "CONFIG_FASTOTA_XZ=y", "CONFIG_FASTOTA_REVERSE=y",
    "CONFIG_FASTOTA_BATCH_ACK=y", "CONFIG_BT_CTRL_CE_LENGTH_TYPE_ORIG=y",
}


def build(profile, root, xmc_d=False, signer=None, rv_bulk=False, rv_tx18=False, grouped_checksum=False):
    if grouped_checksum and not rv_bulk:
        raise ValueError("Grouped checksum requires the RB01 benchmark build")
    if rv_tx18 and not rv_bulk:
        raise ValueError("The RF power option requires the RB01 experimental profile")
    app_only = profile == "application"
    project = ROOT / ("examples/application" if app_only else "firmware")
    name = {"fbl": "fastota_fbl", "application": "fastota_app"}.get(profile, "fastota_demo")
    if rv_bulk:
        name = "fastota_xmcd"
    output = root / "grouped-checksum" / profile if grouped_checksum else root / profile
    output.mkdir(parents=True, exist_ok=True)
    sources = [project / "sdkconfig.defaults"]
    if profile in ("minimal", "fbl"):
        sources.append(project / ("sdkconfig." + profile))
    if xmc_d:
        if profile not in ("embedded", "fbl"):
            raise ValueError("XMC-D timing is only for the embedded or fbl receiver")
        sources.append(project / "sdkconfig.xmc-d")
    if rv_bulk:
        if not xmc_d or profile != "embedded" or signer is not None:
            raise ValueError("RV bulk requires an embedded XMC-D build with physical confirmation")
        sources.append(project / "sdkconfig.rv-bulk")
    defaults = output / "profile.defaults"
    settings = merged_defaults(sources)
    if rv_tx18:
        settings = settings.replace('-rv-xmcd"', '-p18-rv-xmcd"')
        settings += "CONFIG_FASTOTA_RV_TX18=y\n"
    if signer is not None:
        settings += f'CONFIG_FASTOTA_SIGNED_ENTRY=y\nCONFIG_FASTOTA_SIGNER_HEX="{signer}"\n'
    defaults.write_text(settings)
    config = output / "profile.sdkconfig"
    # These files belong exclusively to this script. Preserve the project's
    # own sdkconfig and use isolated build directories for each variant.
    config.unlink(missing_ok=True)
    args = ["idf.py", "-B", str(output), "-D", f"SDKCONFIG={config}",
            "-D", f"SDKCONFIG_DEFAULTS={defaults}", "-D", "IDF_TARGET=esp32c3"]
    args += ["-D", "FASTOTA_BUILD_FBL=" + ("ON" if profile == "fbl" else "OFF"),
             "-D", "FASTOTA_BENCH_GROUP_CHECKSUM=" + ("ON" if grouped_checksum else "OFF"),
             "-D", "FASTOTA_BUILD_RV_BULK=" + ("ON" if rv_bulk else "OFF")]
    subprocess.run([*args, "build"], cwd=project, check=True)
    options = set(config.read_text().splitlines())
    required = {"CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y", "CONFIG_BOOTLOADER_WDT_ENABLE=y",
                "CONFIG_ESP_INT_WDT=y", "CONFIG_ESP_TASK_WDT_EN=y", "CONFIG_ESP_TASK_WDT_INIT=y",
                "CONFIG_ESP_TASK_WDT_PANIC=y", "CONFIG_ESP_TASK_WDT_TIMEOUT_S=5"}
    if profile in ("fbl", "application"):
        required |= {"CONFIG_BOOTLOADER_APP_TEST=y", "CONFIG_BOOTLOADER_NUM_PIN_APP_TEST=3"}
    if profile in ("fbl", "embedded"):
        required |= {"CONFIG_FASTOTA_REVERSE=y", "CONFIG_FASTOTA_XZ=y", "CONFIG_FASTOTA_BATCH_ACK=y"}
        if not rv_bulk:
            required.add("CONFIG_BT_CTRL_CE_LENGTH_TYPE_CE=y")
    if profile == "embedded":
        required.add("CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=498")
    if "CONFIG_FASTOTA_PREERASE_ON_HANDSHAKE=y" in options:
        raise RuntimeError("Stock builds require physical approval before erasing")
    if profile == "fbl":
        required |= {"CONFIG_FASTOTA_DEDICATED=y", 'CONFIG_FASTOTA_TARGET_PROJECT="fastota_app"'}
    if xmc_d:
        required |= {"CONFIG_SPI_FLASH_AUTO_SUSPEND=y", "CONFIG_SPI_FLASH_SUSPEND_TSUS_VAL_US=50",
                     "CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=498"}
    elif "CONFIG_SPI_FLASH_AUTO_SUSPEND=y" in options:
        raise RuntimeError("Generic profile must support devices without flash suspend")
    if rv_bulk:
        required |= BULK_REQUIRED
        if "CONFIG_FASTOTA_PREERASE_ALL=y" in options:
            raise RuntimeError("Bulk assembly requires streaming erases")
    elif {"CONFIG_FASTOTA_RV_BULK=y", "CONFIG_SPI_FLASH_AUTO_CHECK_SUSPEND_STATUS=y"} & options:
        raise RuntimeError("Unexpected bulk flash settings")
    if ("CONFIG_FASTOTA_RV_TX18=y" in options) != rv_tx18:
        raise RuntimeError("Unexpected reverse link transmit power configuration")
    if "CONFIG_SPI_FLASH_FORCE_ENABLE_XMC_C_SUSPEND=y" in options:
        raise RuntimeError("Unsupported XMC-C forced suspend")
    if signer is not None:
        required |= {"CONFIG_FASTOTA_SIGNED_ENTRY=y", f'CONFIG_FASTOTA_SIGNER_HEX="{signer}"'}
    elif "CONFIG_FASTOTA_SIGNED_ENTRY=y" in options:
        raise RuntimeError("Stock firmware must require local approval")
    if required - options:
        raise RuntimeError("Incomplete profile: " + ", ".join(sorted(required - options)))
    if profile == "minimal" and {"CONFIG_FASTOTA_REVERSE=y", "CONFIG_FASTOTA_XZ=y"} & options:
        raise RuntimeError("Minimal build includes optional extensions")
    image = output / (name + ".bin")
    size = image.stat().st_size
    maximum = {"fbl": 0x60000, "application": 0x1C0000}.get(profile, 0x1F0000)
    if size > maximum:
        raise RuntimeError(f"{image.name} exceeds {maximum} bytes")
    print(f"{profile}  {image}  {size:,} bytes", flush=True)
    return image


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=("embedded", "minimal", "fbl", "application", "all"))
    parser.add_argument("--build-root", type=Path, default=ROOT / "build")
    parser.add_argument("--xmc-d", action="store_true",
                        help="opt in to auto-suspend for a qualified 46 40 16 C3 and compatible bootloader")
    parser.add_argument("--signer-public", type=Path, help="opt-in embedded SG01 public point (.sec1, 65 bytes)")
    parser.add_argument("--rv-bulk", action="store_true",
                        help="RB01 performance build, requires embedded --xmc-d and qualified flash")
    parser.add_argument("--rv-tx18", action="store_true",
                        help="request +18 dBm on BF01 return links only, requires a qualified RF setup")
    parser.add_argument("--grouped-checksum", "--bench-group-checksum", action="store_true",
                        help="group the application verifier's XOR loop on a pinned ESP-IDF 6.0.2 --rv-bulk build")
    args = parser.parse_args()
    if args.grouped_checksum and not args.rv_bulk:
        parser.error("--grouped-checksum requires --rv-bulk")
    if args.rv_tx18 and not args.rv_bulk:
        parser.error("--rv-tx18 requires --rv-bulk")
    if args.rv_tx18:
        args.build_root = args.build_root / "tx18"
        print("Experimental BF01 +18 dBm. Verify antenna, supply and regional limits.", flush=True)
    if args.rv_bulk and (args.profile != "embedded" or not args.xmc_d or args.signer_public):
        parser.error("--rv-bulk requires embedded --xmc-d without --signer-public")
    signer = None
    if args.signer_public is not None:
        if args.profile != "embedded":
            parser.error("--signer-public requires embedded")
        point = args.signer_public.read_bytes()
        if len(point) != 65 or point[0] != 4:
            parser.error("Expected an uncompressed P-256 point, never a private key")
        from cryptography.hazmat.primitives.asymmetric import ec
        ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), point)
        signer = point.hex()
        args.build_root = args.build_root / "signed"
    if args.xmc_d and args.profile not in ("embedded", "fbl"):
        parser.error("--xmc-d requires the embedded or fbl profile")
    if args.xmc_d:
        args.build_root = args.build_root / ("rv-bulk-xmc-d" if args.rv_bulk else "xmc-d")
        print("XMC-D only. Check the flash and bootloader before installing.", flush=True)
    if not shutil.which("idf.py"):
        parser.error("Activate the ESP-IDF environment first.")
    variants = ("embedded", "minimal", "fbl", "application") if args.profile == "all" else (args.profile,)
    for variant in variants:
        build(variant, args.build_root.resolve(), args.xmc_d, signer, args.rv_bulk, args.rv_tx18,
              args.grouped_checksum)
    if args.profile == "all":
        tables = [(args.build_root / p / "partition_table/partition-table.bin").read_bytes()
                  for p in ("fbl", "application")]
        if tables[0] != tables[1]:
            raise SystemExit("Loader and application partition tables differ")
