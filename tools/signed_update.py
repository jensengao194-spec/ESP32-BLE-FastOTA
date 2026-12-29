#!/usr/bin/env python3
"""Provision a local P-256 signer or send one signed FastOTA handoff."""

import argparse
import asyncio
import os
import sys
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "clients/desktop"))
from fastota.engine import IDLE, Session, Status
from fastota.image import Image, require
from fastota.transport import connect, discover, uuid


def generate(folder):
    folder = folder.expanduser().resolve()
    require(
        not folder.is_relative_to(ROOT), "Keep the private key outside this checkout"
    )
    folder.mkdir(parents=True, exist_ok=False, mode=0o700)
    key = ec.generate_private_key(ec.SECP256R1())
    with open(
        folder / "signer.pem", "xb", opener=lambda p, flags: os.open(p, flags, 0o600)
    ) as out:
        out.write(
            key.private_bytes(
                serialization.Encoding.PEM,
                serialization.PrivateFormat.PKCS8,
                serialization.NoEncryption(),
            )
        )
    (folder / "public.sec1").write_bytes(
        key.public_key().public_bytes(
            serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
        )
    )
    print("Public key:", folder / "public.sec1")


def frames(key, challenge, digest):
    require(
        isinstance(key, ec.EllipticCurvePrivateKey)
        and isinstance(key.curve, ec.SECP256R1),
        "Expected a P-256 signing key",
    )
    require(len(challenge) == 16 and len(digest) == 32, "Invalid SG01 input")
    der = key.sign(b"SG01" + challenge + digest, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(der)
    data = digest + r.to_bytes(32, "big") + s.to_bytes(32, "big")
    return [bytes([i]) + data[i * 16 : (i + 1) * 16] for i in range(6)]


async def request(port, key, image):
    status = Status.parse(await port.read(4))
    require(
        status.state == IDLE and len(image.data) <= status.capacity,
        "Busy or image too large",
    )
    require(
        await port.read(11) == image.product.encode("ascii"),
        "Wrong application project",
    )
    info = await port.read(16)
    require(
        len(info) == 20 and info[:4] == b"SG01", "No signed listener on this connection"
    )
    async with asyncio.timeout(5):
        for frame in frames(key, info[4:], image.sha):
            await port.client.write_gatt_char(uuid(16), frame, response=True)
    return info[4:], status.slot


async def update(address, key, image):
    async with connect(address) as port:
        challenge, slot = await request(port, key, image)
        # The signed receiver restarts after the last ATT response. Never replay the ticket.
        async with asyncio.timeout(10):
            ticks = 0
            while port.connected:
                await asyncio.sleep(0.1)
                ticks += 1
                # A denied request leaves the application running. Read the
                # reason only if the usual 300 ms handoff did not disconnect.
                if port.connected and ticks % 5 == 0:
                    try:
                        raw = await port.read(4)
                    except Exception:
                        if not port.connected:
                            break
                        raise
                    Status.parse(raw).check_error()
    print("Waiting for the same board in update mode", flush=True)
    async with asyncio.timeout(45) as timer:
        # Reconnect by exact ID and verify the per-boot handoff before any BEGIN.
        async with connect(address) as port:
            require(await port.read(16) == b"FB01" + challenge, "Handoff mismatch")
            status = Status.parse(await port.read(4))
            require(
                status.slot == slot and status.state == IDLE, "Unexpected slot or state"
            )
            require(
                await port.read(11) == image.product.encode("ascii"), "Product changed"
            )

            def report(event, **details):
                print(event, details, flush=True)

            # Only the connection is time-limited. The transfer has its own deadlines.
            timer.reschedule(None)
            await Session(port, report).run(image, mode="full", reboot=True)


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--generate", type=Path, metavar="NEW_DIRECTORY")
    action.add_argument("--scan", action="store_true")
    action.add_argument("--device")
    parser.add_argument("--key", type=Path)
    parser.add_argument("--bin", type=Path)
    args = parser.parse_args()
    if args.generate:
        generate(args.generate)
    elif args.scan:
        for name, address in await discover():
            print(address, name)
    else:
        if not args.key or not args.bin:
            parser.error("--device requires --key and --bin")
        image = Image.parse(args.bin.read_bytes())
        key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
        print(args.device, image.product, image.version, image.sha.hex())
        if input("Authorize this exact application and reboot? Type YES: ") != "YES":
            raise SystemExit(1)
        await update(args.device, key, image)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as exc:  # noqa: BLE001 - report platform-specific BLE errors at the CLI boundary
        sys.exit(f"{type(exc).__name__}: {exc or 'operation timed out'}")
