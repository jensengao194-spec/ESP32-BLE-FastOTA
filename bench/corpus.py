#!/usr/bin/env python3
"""Generate full-slot test images locally using the active ESP-IDF toolchain."""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def toolchain_archives(build_dir):
    gcc = shutil.which("riscv32-esp-elf-gcc")
    if not gcc:
        raise SystemExit("Activate the ESP-IDF v6.0.2 environment first.")
    base = Path(gcc).resolve().parents[1]
    arch = Path("rv32imc_zicsr_zifencei") / "ilp32"
    pico = base / "picolibc" / "riscv32-esp-elf" / "lib" / arch
    newlib = base / "riscv32-esp-elf" / "lib" / arch
    components = build_dir / "esp-idf"
    gccdirs = sorted((base / "lib/gcc/riscv32-esp-elf").glob("*/" + str(arch)))
    return [
        pico / "libstdc++.a", pico / "libc.a",
        components / "lwip/liblwip.a",
        components / "wpa_supplicant/libwpa_supplicant.a",
        newlib / "libm.a", newlib / "libc.a", newlib / "libc_nano.a",
        newlib / "libstdc++exp.a",
        *(p / "libgcc.a" for p in gccdirs),
        components / "mbedtls/mbedtls/library/libtfpsacrypto.a",
        newlib / "libstdc++.a",
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "build/embedded")
    parser.add_argument("--out", type=Path, default=ROOT / "build/workloads")
    parser.add_argument("--no-code", action="store_true",
                        help="generate only the PRNG and lookup-table images")
    opts = parser.parse_args()
    template = opts.build / "fastota_demo.bin"
    if not template.is_file():
        parser.error("Build the embedded profile first.")
    cmd = [sys.executable, str(ROOT / "bench/images.py"), str(template), "--out", str(opts.out)]
    if not opts.no_code:
        for archive in toolchain_archives(opts.build):
            if archive.is_file():
                cmd.extend(["--archive", str(archive)])
            else:
                print(f"Skipping missing archive {archive.name}", file=sys.stderr)
    subprocess.run(cmd, check=True)


if __name__ == "__main__":
    main()
