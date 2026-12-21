import argparse
import asyncio
import sys
from pathlib import Path

from .engine import Session
from .image import Image
from .transport import check_backend, connect, discover


def report(event, *, simulated=False, **details):
    print(event.upper(), *(f"{k}={v}" for k, v in details.items()), flush=True)
    if event == "confirm" and not simulated:
        print(
            "Match the digest and press the physical board button now. 核对摘要后按板上确认键。",
            flush=True,
        )


async def run(args):
    if args.simulate:
        print("OFFLINE SIMULATION / 离线模拟", flush=True)
    if args.scan:
        for name, address in await discover(args.simulate):
            print(address, name)
        return
    if args.bin:
        image = Image.parse(args.bin.read_bytes())
    else:
        from .sim import example

        image = Image.parse(example())
    print(args.device, image.product, image.version, len(image.data), image.sha.hex().upper()[:16])
    if not args.yes and input("Start? [y/N] ").strip().lower() != "y":
        raise asyncio.CancelledError
    base = Image.parse(args.simulate_base.read_bytes()).data if args.simulate_base else None
    async with connect(args.device, args.simulate, base) as port:

        def emit(event, **details):
            report(event, simulated=args.simulate, **details)

        await Session(port, emit).run(
            image, args.mode, args.delta, args.window, args.reboot, xz_paths=args.xz
        )


def main():
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="backslashreplace")
    parser = argparse.ArgumentParser(description="ESP32-C3 FastOTA over BLE")
    parser.add_argument(
        "--check-backend", action="store_true", help="check the native BLE imports without scanning"
    )
    parser.add_argument("--scan", action="store_true", help="list names and device IDs")
    parser.add_argument("--simulate", action="store_true", help="offline reference board")
    parser.add_argument(
        "--simulate-base", type=Path, help="running application for offline delta tests"
    )
    parser.add_argument("--device", help="exact ID from --scan (macOS UUID or BLE address)")
    parser.add_argument("--bin", type=Path, help="complete ESP-IDF application")
    parser.add_argument(
        "--delta", action="append", default=[], type=Path, help="repeat for multiple sidecars"
    )
    parser.add_argument(
        "--xz", action="append", default=[], type=Path, help="optional XZ01 .fxz sidecar"
    )
    parser.add_argument(
        "--mode", choices=["auto", "raw", "zlib", "full", "delta"], default="auto"
    )
    parser.add_argument("--window", type=int, default=64)
    parser.add_argument("--yes", action="store_true", help="skip host prompt only")
    parser.add_argument("--reboot", action="store_true", help="request reboot after READY")
    args = parser.parse_args()
    if args.check_backend:
        if len(sys.argv) != 2:
            parser.error("--check-backend must be used alone")
        try:
            print(check_backend())
        except (ImportError, OSError, RuntimeError, ValueError) as exc:
            print(f"BLE backend unavailable: {exc}", file=sys.stderr)
            return 1
        return 0
    if args.simulate_base and not args.simulate:
        parser.error("--simulate-base requires --simulate")
    if not args.scan and not args.simulate and not (args.device and args.bin):
        parser.error("specify --device and --bin, or --scan")
    if args.simulate:
        args.device = "SIM-01"
    try:
        asyncio.run(run(args))
    except (KeyboardInterrupt, asyncio.CancelledError):
        print("Cancelled", file=sys.stderr)
        return 130
    except Exception as exc:  # noqa: BLE001 - normalize platform BLE errors at CLI boundary
        print(f"{type(exc).__name__}: {exc or 'operation timed out'}", file=sys.stderr)
        return 1
    return 0
