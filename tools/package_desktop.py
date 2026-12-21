#!/usr/bin/env python3
"""Smoke-test and archive a native PyInstaller GUI and CLI on the build host."""
import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CLIENT = ROOT / "clients" / "desktop"


def package(output):
    if sys.platform not in {"linux", "win32"}:
        raise SystemExit("Use clients/apple/build-mac.sh on macOS")
    os_name, ext, fmt = ("Windows", ".exe", "zip") if sys.platform == "win32" else ("Linux", "", "gztar")
    arch = platform.machine().lower()
    arch = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64"}.get(arch, arch)
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as scratch:
        work = Path(scratch)
        base = f"FastOTA-{os_name}-{arch}"
        dist = work / base
        subprocess.run([sys.executable, "-m", "PyInstaller", "--noconfirm", "--distpath", str(dist),
                        "--workpath", str(work / "pyi"), "FastOTA.spec"], cwd=CLIENT, check=True)
        for doc in ["LICENSE", "NOTICE.md"]:
            shutil.copy2(ROOT / doc, dist / doc)
        shutil.copy2(CLIENT / "README.md", dist / "README.md")
        shutil.copytree(CLIENT / "licenses", dist / "licenses")
        cli = dist / "fastota-cli" / ("fastota-cli" + ext)
        gui = dist / "FastOTA" / ("FastOTA" + ext)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        for cmd in ([cli, "--check-backend"],
                    [cli, "--simulate", "--yes", "--mode", "full"],
                    [cli, "--simulate", "--yes", "--mode", "raw", "--reboot"],
                    [gui, "--smoke-test", "--fallback-font", "--zh"],
                    [gui, "--smoke-test", "--check-backend", "--en", "--snapshot", work / f"{base}-en.png"],
                    [gui, "--smoke-test", "--check-backend", "--zh", "--snapshot", work / f"{base}-zh.png"]):
            subprocess.run(cmd, env=env, cwd=work, timeout=90, check=True)
        captures = ["en", "zh"]
        if os.environ.get("FASTOTA_TEST_NATIVE_GUI") == "1":
            native = dict(os.environ, QT_QPA_PLATFORM="windows" if ext else "xcb")
            cmd = [gui, "--smoke-test", "--zh", "--snapshot", work / f"{base}-native.png"]
            if not ext:
                cmd[:0] = ["xvfb-run", "-a"]
            subprocess.run(cmd, env=native, cwd=work, timeout=90, check=True)
            captures.append("native")
        for language in captures:
            capture = work / f"{base}-{language}.png"
            if not capture.is_file() or not capture.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"):
                raise RuntimeError(f"Missing or invalid GUI screenshot: {capture}")
            shutil.copy2(capture, output / capture.name)
        archive = shutil.make_archive(str(output / base), fmt, work, base)
        print(f"Packaged {archive}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    package(parser.parse_args().output.resolve())
