"""Load the native BLE stack only for diagnosis or a real device session."""

import asyncio
import sys
from contextlib import asynccontextmanager

from .image import require


def uuid(n):
    return f"fbb100{n:02x}-29dc-4d46-b1f4-6c527632b45d"


def check_backend():
    """Resolve the native scanner and client without opening an adapter."""
    from bleak.backends.client import get_platform_client_backend_type
    from bleak.backends.scanner import get_platform_scanner_backend_type

    client, client_backend = get_platform_client_backend_type()
    scanner, scanner_backend = get_platform_scanner_backend_type()
    require(client_backend == scanner_backend, "Scanner and client have different BLE backends")
    return f"{client_backend.value} · {scanner.__name__} · {client.__name__}"


async def discover(simulate=False):
    if simulate:
        return [("FastOTA-C3 · SIM", "SIM-01")]
    from bleak import BleakScanner

    results = await BleakScanner.discover(timeout=4, service_uuids=[uuid(1)], return_adv=True)
    return sorted(
        (ad.local_name or device.name or "FastOTA", device.address)
        for device, ad in results.values()
        if uuid(1) in ad.service_uuids
    )


class Native:
    def __init__(self, client, device):
        self.client = client
        self.service = client.services.get_service(uuid(1))
        require(self.service, "FastOTA service missing")
        self.data = self.service.get_characteristic(uuid(3))
        require(self.data, "Data characteristic missing")
        self.response_supported = "write" in self.data.properties
        self.response = "write-without-response" not in self.data.properties
        self.can_send = None
        if sys.platform == "darwin":
            peripheral = device.details[0]
            self.can_send = getattr(peripheral, "canSendWriteWithoutResponse", None)
            if not self.can_send:
                self.response = True
        require(
            not self.response or self.response_supported, "No supported data write method"
        )

    @property
    def connected(self):
        return self.client.is_connected

    @property
    def maximum(self):
        return self.data.max_write_without_response_size

    async def subscribe(self, callback):
        await self.client.start_notify(uuid(4), lambda _, value: callback(value))

    async def read(self, n):
        char = self.service.get_characteristic(uuid(n))
        if not char and n in (5, 6, 9, 10, 14, 15):
            return b""
        require(char, f"Missing characteristic {n}")
        async with asyncio.timeout(5):
            return bytes(await self.client.read_gatt_char(char, use_cached=False))

    async def control(self, value):
        async with asyncio.timeout(8):
            await self.client.write_gatt_char(uuid(2), value, response=True)

    async def wait_writable(self):
        # CoreBluetooth returns before queue space is available. WinRT and BlueZ
        # expose async completion / InProgress handling through Bleak.
        if self.can_send and not self.response:
            deadline = asyncio.get_running_loop().time() + 0.18
            while not self.can_send():
                if not self.connected:
                    raise ConnectionError("Device disconnected")
                remaining = deadline - asyncio.get_running_loop().time()
                if remaining <= 0:
                    return False
                await asyncio.sleep(min(0.001, remaining))
        return True

    def write_without_response_ready(self):
        return not self.can_send or bool(self.can_send())

    async def write(self, packet):
        await self.client.write_gatt_char(self.data, packet, response=self.response)

    async def write_response(self, packet):
        require(self.response_supported, "Data characteristic does not support write with response")
        await self.client.write_gatt_char(self.data, packet, response=True)


@asynccontextmanager
async def connect(address, simulate=False, base=None):
    if simulate:
        from .sim import Board

        yield Board(delay=0.001, base=base)
        return
    from bleak import BleakClient, BleakScanner

    device = await BleakScanner.find_device_by_filter(
        lambda dev, ad: (
            uuid(1) in ad.service_uuids and dev.address.casefold() == address.casefold()
        ),
        timeout=10,
        service_uuids=[uuid(1)],
    )
    require(device, f"FastOTA device not found: {address}")
    async with BleakClient(device, timeout=15) as client:
        yield Native(client, device)
