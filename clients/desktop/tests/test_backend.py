"""The diagnostic must resolve both classes without constructing a scanner."""
import io
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from enum import Enum
from types import SimpleNamespace
from unittest.mock import patch

from fastota import cli
from fastota.transport import check_backend


class Backend(Enum):
    WINDOWS = "winrt"
    LINUX = "bluez"


class NoAdapter:
    def __init__(self):
        raise AssertionError("unexpected access to the BLE adapter")


class DiagnosticTests(unittest.TestCase):
    def test_offline_resolver(self):
        modules = {
            "bleak.backends.client": SimpleNamespace(
                get_platform_client_backend_type=lambda: (NoAdapter, Backend.WINDOWS)
            ),
            "bleak.backends.scanner": SimpleNamespace(
                get_platform_scanner_backend_type=lambda: (NoAdapter, Backend.WINDOWS)
            ),
        }
        with patch.dict(sys.modules, modules):
            self.assertIn("winrt", check_backend())
            modules["bleak.backends.scanner"].get_platform_scanner_backend_type = lambda: (
                NoAdapter,
                Backend.LINUX,
            )
            with self.assertRaisesRegex(ValueError, "different BLE backends"):
                check_backend()

    def test_check_backend_never_starts_transfer(self):
        output = io.StringIO()
        with (
            patch.object(sys, "argv", ["fastota-cli", "--check-backend"]),
            patch.object(cli, "check_backend", return_value="bluez"),
            patch.object(cli, "run") as transfer,
            redirect_stdout(output),
        ):
            self.assertEqual(cli.main(), 0)
            self.assertIn("bluez", output.getvalue())
            transfer.assert_not_called()

    def test_missing_dependency(self):
        error = io.StringIO()
        with (
            patch.object(sys, "argv", ["fastota-cli", "--check-backend"]),
            patch.object(cli, "check_backend", side_effect=ImportError("missing module")),
            redirect_stderr(error),
        ):
            self.assertEqual(cli.main(), 1)
            self.assertIn("missing module", error.getvalue())

    def test_refuse_mixed_flags(self):
        with (
            patch.object(sys, "argv", ["fastota-cli", "--check-backend", "--scan"]),
            patch.object(cli, "run") as transfer,
            redirect_stderr(io.StringIO()),
            self.assertRaises(SystemExit) as raised,
        ):
            cli.main()
        self.assertEqual(raised.exception.code, 2)
        transfer.assert_not_called()
