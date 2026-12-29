import contextlib
import io
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

try:
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, utils
except ImportError:
    raise unittest.SkipTest("Install cryptography to exercise the optional SG01 tool")

from tools import signed_update as sg  # noqa: I001
from fastota.sim import Board, example


class Peer(Board):
    def __init__(self, info):
        super().__init__()
        self.info = info
        self.client = self
        self.frames = []

    async def read(self, n):
        return self.info if n == 16 else await super().read(n)

    async def write_gatt_char(self, char, data, response):
        assert char == "fbb10010-29dc-4d46-b1f4-6c527632b45d" and response
        assert data[0] == len(self.frames) and len(data) == 17
        self.frames.append(data[1:])
        if len(self.frames) == 6:
            self.connected = False


class SignedTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.key = ec.generate_private_key(ec.SECP256R1())
        self.image = sg.Image.parse(example())
        self.challenge = os.urandom(16)

    def test_provision(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp) / "keys"
            sg.generate(p)
            with self.assertRaises(FileExistsError):
                sg.generate(p)
            key = serialization.load_pem_private_key(
                (p / "signer.pem").read_bytes(), None
            )
            self.assertEqual(
                (p / "public.sec1").read_bytes(),
                key.public_key().public_bytes(
                    serialization.Encoding.X962,
                    serialization.PublicFormat.UncompressedPoint,
                ),
            )
            self.assertFalse((p / "signer.pem").stat().st_mode & 0o077)

    async def test_signature(self):
        peer = Peer(b"SG01" + self.challenge)
        await sg.request(peer, self.key, self.image)
        wire = b"".join(peer.frames)
        self.assertEqual(wire[:32], self.image.sha)
        signature = utils.encode_dss_signature(
            int.from_bytes(wire[32:64], "big"), int.from_bytes(wire[64:], "big")
        )

        def verify(key, value):
            key.public_key().verify(signature, value, ec.ECDSA(hashes.SHA256()))

        msg = peer.info + self.image.sha
        verify(self.key, msg)
        for offset in (0, 4, 51):
            bad = bytearray(msg)
            bad[offset] ^= 1
            with self.assertRaises(InvalidSignature):
                verify(self.key, bytes(bad))
        with self.assertRaises(InvalidSignature):
            verify(ec.generate_private_key(ec.SECP256R1()), msg)

    async def test_missing_capability(self):
        peer = Peer(b"")
        with self.assertRaises(ValueError):
            await sg.request(peer, self.key, self.image)
        self.assertFalse(peer.frames)

    async def test_denied_handoff(self):
        class Denied(Peer):
            async def write_gatt_char(self, *args, **kwargs):
                await super().write_gatt_char(*args, **kwargs)
                self.connected = True  # refused entry leaves the application running

            def status(self):
                status = bytearray(super().status())
                if len(self.frames) == 6:
                    status[1:3] = bytes((7, 11))
                return bytes(status)

        peer = Denied(b"SG01" + self.challenge)

        @contextlib.asynccontextmanager
        async def connect(address):
            self.assertEqual(address, "selected")
            yield peer

        with patch.object(sg, "connect", connect):
            with self.assertRaisesRegex(RuntimeError, "Board error 11: power mode"):
                await sg.update("selected", self.key, self.image)
        self.assertEqual(len(peer.frames), 6)
        self.assertFalse(peer.commands)

    async def test_handoff(self):
        for expected in (False, True):
            board = Peer(b"FB01" + (self.challenge if expected else bytes(16)))
            peers = iter([Peer(b"SG01" + self.challenge), board])

            @contextlib.asynccontextmanager
            async def connect(address, peers=peers):
                self.assertEqual(address, "selected")
                yield next(peers)

            with (
                patch.object(sg, "connect", connect),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                if expected:
                    await sg.update("selected", self.key, self.image)
                    self.assertEqual(board.commands[-1], b"\x05")
                else:
                    with self.assertRaisesRegex(ValueError, "Handoff mismatch"):
                        await sg.update("selected", self.key, self.image)
                    self.assertFalse(board.commands)
