"""Single-owner, ordered FastOTA transfer. Each retry uses a new connection."""

import asyncio
import struct
from collections import deque
from contextlib import suppress
from dataclasses import dataclass
from time import monotonic

from .image import Capabilities, choose, require

IDLE, HEADER, CONFIRM, PREPARE, RECEIVE, VERIFY, READY, ERROR = range(8)
ERRORS = (
    "unknown",
    "protocol",
    "length",
    "cancelled/disconnected",
    "flash",
    "SHA-256",
    "invalid image",
    "resources",
    "boot selection",
    "missing or stale operating conditions",
    "motion detected",
    "power mode does not permit updates",
    "insufficient power",
    "device busy",
    "device fault",
)


@dataclass(frozen=True)
class Status:
    state: int
    error: int
    window: int
    ack: int
    total: int
    capacity: int
    payload: int
    slot: int

    @classmethod
    def parse(cls, data):
        require(len(data) == 20 and data[0] == 1 and data[-1] == 0xC3, "Unsupported status or chip")
        status = cls(*struct.unpack("<BBBIIIHB", data[1:-1]))
        require(
            status.state <= ERROR and status.slot in (0, 1) and status.capacity,
            "Invalid board status",
        )
        return status

    def check_error(self):
        if self.state == ERROR or self.error:
            name = ERRORS[self.error] if self.error < len(ERRORS) else "unknown"
            raise RuntimeError(f"Board error {self.error}: {name}")


async def capabilities(port, status):
    product = (await port.read(11)).decode("ascii")
    base = await port.read(6)
    link = await port.read(9)
    return Capabilities(
        product,
        status.capacity,
        link if len(link) == 10 and link.startswith(b"FT01") else b"",
        await port.read(5) == b"ZL01",
        base[4:] if len(base) == 36 and base.startswith(b"DP01") else b"",
        await port.read(10) == b"DP02",
        await port.read(14) == b"XZ01",
    )


class Session:
    def __init__(self, port, emit, cancelled=lambda: False):
        self.port, self.emit, self.cancelled = port, emit, cancelled
        self.queue = asyncio.Queue()
        self.sent = 0
        self.started = self.committed = False

    def check(self):
        if not self.port.connected:
            raise ConnectionError("Device disconnected")
        if not self.committed and self.cancelled():
            raise asyncio.CancelledError

    def notify(self, raw):
        self.queue.put_nowait((bytes(raw), self.sent))

    def decode(self, event):
        raw, issued = event
        status = Status.parse(raw)
        status.check_error()
        require(status.ack <= issued, "ACK beyond issued data")
        if status.state in (RECEIVE, VERIFY, READY):
            require(status.total == self.total, "Unexpected wire length")
        return status

    async def update(self):
        self.check()
        try:
            event = await asyncio.wait_for(self.queue.get(), 0.20)
        except TimeoutError:
            event = (await self.port.read(4), self.sent)
        self.check()
        return self.decode(event)

    async def run(self, image, mode="auto", paths=(), window=64, reboot=False, xz_paths=()):
        require(1 <= window <= 255, "Window must be 1..255")
        async with asyncio.timeout(20):
            await self.port.subscribe(self.notify)
            initial = Status.parse(await self.port.read(4))
            require(initial.state in (IDLE, ERROR), f"Device busy (state {initial.state})")
            caps = await capabilities(self.port, initial)
        wire = choose(
            image,
            caps,
            mode,
            paths,
            lambda msg: self.emit("warning", message=msg),
            xz_paths=xz_paths,
        )
        self.total = len(wire.data)
        self.emit(
            "plan",
            product=image.product,
            version=image.version,
            slot=initial.slot,
            capacity=caps.capacity,
            codec=wire.name,
            size=len(image.data),
            wire=self.total,
            digest=image.sha.hex().upper()[:16],
            link=caps.link.hex() or "legacy",
            base=caps.base.hex() or "-",
        )
        self.check()
        self.queue = asyncio.Queue()
        second = b"\x02" + image.sha[15:]
        if (
            wire.code in (6, 10)
            and len(image.data) >= 65536
            and self.port.maximum >= 134
            and await self.port.read(15) == b"PE01"
        ):
            second += struct.pack("<I", len(image.data)) + image.data[:112]
        self.check()
        self.started = True
        begin = monotonic()
        try:
            async with asyncio.timeout(150):
                await self.port.control(
                    struct.pack("<BI", wire.code | (128 if caps.link else 0), self.total)
                    + image.sha[:15]
                )
                self.check()
                await self.port.control(second)
                self.emit("confirm", digest=image.sha.hex().upper()[:16])
                while True:
                    status = await self.update()
                    if status.state == RECEIVE:
                        break
                    require(
                        status.state in (IDLE, HEADER, CONFIRM, PREPARE), "Unexpected BEGIN state"
                    )
            start = monotonic()
            await self.stream(wire.data, status, bool(caps.link), window, start)
            self.check()
            self.committed = True
            self.emit("verify")
            async with asyncio.timeout(30):
                await self.port.control(b"\x03")
                while True:
                    status = await self.update()
                    if status.state == READY:
                        require(status.ack == self.total, "Incomplete READY")
                        break
                    require(status.state in (RECEIVE, VERIFY), "Unexpected commit state")
            end = monotonic()
            self.check()
            if reboot:
                await self.port.control(b"\x05")
            self.emit(
                "ready",
                begin_ready_s=round(end - begin, 4),
                receive_ready_s=round(end - start, 4),
                wire_KiB_s=round(self.total / 1024 / (end - start), 2),
                image_KiB_s=round(len(image.data) / 1024 / (end - start), 2),
            )
        except BaseException:
            if self.started and not self.committed and self.port.connected:
                with suppress(Exception):
                    await asyncio.wait_for(self.port.control(b"\x04"), 2)
            raise

    async def stream(self, data, status, fast, requested, start):
        prefix = 1 if fast else 4
        payload = min(status.payload, self.port.maximum - prefix)
        window = min(status.window, requested, 64 if fast else 32)
        require(window > 0 and payload > 0, "Invalid window or payload")
        self.emit("receive", payload=payload, window=window, maximum=self.port.maximum)
        pending = deque()
        wire = memoryview(data)
        ready = getattr(self.port, "write_without_response_ready", None)
        ack = sequence = 0
        response_mode = False
        last_report = 0
        deadline = monotonic() + 12
        while ack < self.total:
            self.check()
            if monotonic() >= deadline:
                raise TimeoutError("Cumulative ACK stalled")
            if not self.queue.empty() or len(pending) >= window or self.sent == self.total:
                status = await self.update()
                if status.state in (HEADER, CONFIRM, PREPARE):
                    continue
                require(status.state == RECEIVE, "Unexpected data state")
                if status.ack <= ack:
                    continue
                ack = status.ack
                while pending and pending[0] <= ack:
                    pending.popleft()
                now = monotonic()
                deadline = now + 12
                if now - last_report >= 0.1 or ack == self.total:
                    self.emit(
                        "progress",
                        ack=ack,
                        total=self.total,
                        wire_KiB_s=round(ack / 1024 / (now - start), 2),
                    )
                    last_report = now
                continue
            async with asyncio.timeout(10):
                use_response = response_mode
                if response_mode and callable(ready) and ready():
                    response_mode = use_response = False
                # A packet awaiting cumulative ACK never changes write method.
                writable = True if response_mode else await self.port.wait_writable()
                self.check()
                if not self.queue.empty():
                    continue
                if writable is False:
                    status = await self.update()
                    if status.state in (HEADER, CONFIRM, PREPARE):
                        continue
                    require(status.state == RECEIVE, "Unexpected data state")
                    if status.ack > ack:
                        ack = status.ack
                        while pending and pending[0] <= ack:
                            pending.popleft()
                        now = monotonic()
                        deadline = now + 12
                        if now - last_report >= 0.1 or ack == self.total:
                            self.emit(
                                "progress",
                                ack=ack,
                                total=self.total,
                                wire_KiB_s=round(ack / 1024 / (now - start), 2),
                            )
                            last_report = now
                    if pending or ack != self.sent:
                        continue
                    writer = getattr(self.port, "write_response", None)
                    if not getattr(self.port, "response_supported", False) or not callable(writer):
                        continue
                    response_mode = use_response = True
                if not self.queue.empty():
                    continue
                # Only assemble a packet after host credits and queued status
                # are settled. The slice is a view; only the final packet owns bytes.
                end = min(self.sent + payload, self.total)
                head = bytes([sequence & 255]) if fast else struct.pack("<I", self.sent)
                packet = head + wire[self.sent : end]
                self.sent = end
                pending.append(self.sent)
                sequence += 1
                if use_response:
                    await self.port.write_response(packet)
                else:
                    await self.port.write(packet)
            if sequence % 16 == 0:
                await asyncio.sleep(0)
