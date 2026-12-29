"""ESP-IDF image parsing and bounded FastOTA RAW, ZL01, DP01/02 and XZ01 encodings."""

import hashlib
import lzma
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

XZ01 = b"XZ01"
XZ_MAGIC = b"\xfd7zXZ\0"
XZ_MAX_DICT = 2 * 1024 * 1024
XZ_MAX_EXTRA = 1024 * 1024
XZ_DECODE_MEMORY = 8 * 1024 * 1024
IO_CHUNK = 64 * 1024


def digest(data):
    return hashlib.sha256(data).digest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


@dataclass(frozen=True)
class Image:
    data: bytes
    product: str
    version: str
    sha: bytes

    @classmethod
    def parse(cls, data):
        require(
            len(data) >= 144
            and data[0] == 0xE9
            and 1 <= data[1] <= 16
            and data[12:14] == b"\x05\0"
            and data[23] == 1
            and data[32:36] == b"\x32\x54\xcd\xab",
            "Invalid ESP32-C3 app header",
        )
        pos, checksum = 24, 0xEF
        for i in range(data[1]):
            require(pos + 8 <= len(data), "Truncated segment header")
            size = struct.unpack_from("<I", data, pos + 4)[0]
            pos += 8
            require(
                size % 4 == 0 and (i or size >= 256) and pos + size <= len(data),
                "Invalid segment length",
            )
            for value in data[pos : pos + size]:
                checksum ^= value
            pos += size
        end = (pos + 16) & ~15
        require(end + 32 == len(data), "Expected one complete unsigned application")
        require(data[end - 1] == checksum, "Image checksum mismatch")
        require(data[end:] == digest(data[:end]), "Embedded SHA-256 mismatch")

        def field(offset):
            raw, nul, _ = data[offset : offset + 32].partition(b"\0")
            require(
                nul and raw and raw.isascii() and raw.decode().isprintable(),
                "Invalid ESP app descriptor",
            )
            return raw.decode("ascii")

        return cls(data, field(80), field(48), digest(data))


@dataclass(frozen=True)
class Capabilities:
    product: str
    capacity: int
    link: bytes = b""
    zlib: bool = False
    base: bytes = b""
    compact: bool = False
    xz: bool = False


@dataclass(frozen=True)
class Wire:
    code: int
    name: str
    data: bytes


def inflate(stream, limit):
    decoder = zlib.decompressobj()
    out = decoder.decompress(stream, limit + 1)
    require(
        len(out) <= limit and decoder.eof and not decoder.unused_data,
        "Invalid or oversized zlib stream",
    )
    return out


def records(wire, compact, source_limit):
    size = int.from_bytes(wire[:4], "little")
    data = inflate(wire[36:], size + 8192 * 6)
    pos = written = count = 0
    while pos < len(data):
        count += 1
        require(count <= 8192 and pos + 6 <= len(data), "Invalid delta record count")
        src, n = struct.unpack_from("<IH", data, pos)
        pos += 6
        written += n
        require(n and written <= size, "Invalid delta destination")
        copy = compact and src != 0xFFFFFFFF and bool(src & 0x80000000)
        if copy:
            src &= 0x7FFFFFFF
        if src != 0xFFFFFFFF:
            require(src + n <= source_limit, "Invalid delta source")
        payload = b"" if copy else data[pos : pos + n]
        require(copy or len(payload) == n, "Truncated delta data")
        pos += len(payload)
        yield src, n, payload
    require(written == size, "Incomplete delta output")


def sidecar(blob, image, caps):
    name, wire = blob[:4], blob[68:]
    compact = name == b"DP02"
    require(name == b"DP01" or (compact and caps.compact), "Unsupported delta codec")
    require(
        44 <= len(wire) <= caps.capacity and len(caps.base) == 32 and wire[4:36] == caps.base,
        "Delta base mismatch",
    )
    require(
        blob[4:36] == image.sha
        and blob[36:68] == digest(wire)
        and int.from_bytes(wire[:4], "little") == len(image.data),
        "Delta target, size or wire hash mismatch",
    )
    # Only slot size is advertised. The device checks actual base bytes and final hash.
    for _ in records(wire, compact, caps.capacity):
        pass
    return Wire(8 if compact else 7, name.decode(), wire)


def _vli(data, pos, end):
    value = shift = count = 0
    while count < 9:
        require(pos < end, "Truncated XZ variable integer")
        byte = data[pos]
        pos += 1
        value |= (byte & 0x7F) << shift
        count += 1
        if not byte & 0x80:
            require(count == 1 or byte != 0, "Non-canonical XZ variable integer")
            return value, pos
        shift += 7
    raise ValueError("Invalid XZ variable integer")


def _xz_container(stream):
    """Check the XZ container without expanding its contents."""
    require(len(stream) >= 32 and stream[:6] == XZ_MAGIC, "Invalid XZ signature")
    require(stream[6:8] == b"\0\1", "XZ must use CRC32 with reserved flags clear")
    require(
        zlib.crc32(stream[6:8]) & 0xFFFFFFFF == int.from_bytes(stream[8:12], "little"),
        "XZ stream header CRC mismatch",
    )
    footer_start = len(stream) - 12
    footer = stream[footer_start:]
    require(footer[10:] == b"YZ", "XZ padding or trailing data is not allowed")
    require(footer[8:10] == stream[6:8], "XZ header and footer flags differ")
    require(
        zlib.crc32(footer[4:10]) & 0xFFFFFFFF == int.from_bytes(footer[:4], "little"),
        "XZ stream footer CRC mismatch",
    )

    index_size = (int.from_bytes(footer[4:8], "little") + 1) * 4
    index_start = footer_start - index_size
    require(index_start >= 12, "Invalid XZ index size")
    index = stream[index_start:footer_start]
    require(
        zlib.crc32(index[:-4]) & 0xFFFFFFFF == int.from_bytes(index[-4:], "little"),
        "XZ index CRC mismatch",
    )
    index_end = len(index) - 4
    require(index and index[0] == 0, "Invalid XZ index indicator")
    count, index_pos = _vli(index, 1, index_end)
    require(count <= index_end - index_pos, "Invalid XZ block count")

    block_pos = 12
    for _ in range(count):
        unpadded_size, index_pos = _vli(index, index_pos, index_end)
        uncompressed_size, index_pos = _vli(index, index_pos, index_end)
        require(block_pos < index_start, "Missing XZ block")
        header_size = (stream[block_pos] + 1) * 4
        require(header_size >= 8 and block_pos + header_size <= index_start, "Invalid XZ block header")
        header = stream[block_pos : block_pos + header_size]
        require(
            zlib.crc32(header[:-4]) & 0xFFFFFFFF == int.from_bytes(header[-4:], "little"),
            "XZ block header CRC mismatch",
        )
        flags = header[1]
        require(flags & 0x3F == 0, "XZ must contain exactly one filter")
        pos = 2
        header_compressed = header_uncompressed = None
        if flags & 0x40:
            header_compressed, pos = _vli(header, pos, header_size - 4)
        if flags & 0x80:
            header_uncompressed, pos = _vli(header, pos, header_size - 4)
        filter_id, pos = _vli(header, pos, header_size - 4)
        properties_size, pos = _vli(header, pos, header_size - 4)
        require(filter_id == 0x21 and properties_size == 1, "XZ must use LZMA2 only")
        require(pos < header_size - 4, "Missing LZMA2 dictionary property")
        prop = header[pos]
        pos += 1
        require(prop <= 40, "Invalid LZMA2 dictionary property")
        dictionary = 0xFFFFFFFF if prop == 40 else (2 | (prop & 1)) << (prop // 2 + 11)
        require(dictionary <= XZ_MAX_DICT, "XZ dictionary exceeds 2 MiB")
        require(
            header_uncompressed is None or header_uncompressed == uncompressed_size,
            "XZ uncompressed length mismatch",
        )
        require(not any(header[pos : header_size - 4]), "Invalid XZ block header padding")

        compressed_size = unpadded_size - header_size - 4
        require(compressed_size >= 0, "Invalid XZ block length")
        require(
            header_compressed is None or header_compressed == compressed_size,
            "XZ compressed length mismatch",
        )
        padding = (-unpadded_size) % 4
        check_end = block_pos + unpadded_size + padding
        require(check_end <= index_start, "Truncated XZ block")
        require(
            not any(
                stream[block_pos + unpadded_size - 4 : block_pos + unpadded_size - 4 + padding]
            ),
            "Invalid XZ block padding",
        )
        block_pos = check_end

    require(index_pos <= index_end, "Invalid XZ index records")
    padding = index_end - index_pos
    require(padding <= 3 and not any(index[index_pos:index_end]), "Invalid XZ index padding")
    require(block_pos == index_start, "Multiple XZ streams or unindexed data are not allowed")
    return count


def decode_xz(wire, target_size, expected_sha, capacity, collect=False):
    """Validate one bounded XZ wire; optionally return its verified output."""
    require(4 <= len(wire) <= min(0xFFFFFFFF, capacity + XZ_MAX_EXTRA), "Invalid XZ wire length")
    size = int.from_bytes(wire[:4], "little")
    require(size == target_size and 0 < size <= capacity, "XZ target length mismatch or slot overflow")
    stream = wire[4:]
    _xz_container(stream)

    try:
        decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ, memlimit=XZ_DECODE_MEMORY)
    except lzma.LZMAError as exc:
        raise ValueError("Invalid XZ stream") from exc
    pos = produced = 0
    hasher = hashlib.sha256()
    output = bytearray() if collect else None
    while True:
        if decoder.needs_input:
            if pos >= len(stream):
                break
            incoming = stream[pos : pos + IO_CHUNK]
            pos += len(incoming)
        else:
            incoming = b""
        limit = min(IO_CHUNK, size - produced + 1)
        try:
            chunk = decoder.decompress(incoming, max_length=limit)
        except lzma.LZMAError as exc:
            raise ValueError("Corrupt XZ stream") from exc
        if chunk:
            produced += len(chunk)
            require(produced <= size, "XZ output exceeds target length")
            hasher.update(chunk)
            if output is not None:
                output.extend(chunk)
        if decoder.eof:
            require(pos == len(stream) and not decoder.unused_data, "XZ trailing data is not allowed")
            break
        require(not (decoder.needs_input and pos >= len(stream)), "Truncated XZ stream")
    require(produced == size and hasher.digest() == expected_sha, "XZ output length or SHA-256 mismatch")
    return bytes(output) if output is not None else None


def xz_sidecar(blob, image, caps):
    require(len(blob) >= 68 + 4 + 32 and blob[:4] == XZ01, "Invalid XZ01 sidecar")
    require(caps.xz, "Device does not support XZ01")
    wire = blob[68:]
    require(blob[4:36] == image.sha, "XZ target hash mismatch")
    require(blob[36:68] == digest(wire), "XZ wire hash mismatch")
    decode_xz(wire, len(image.data), image.sha, caps.capacity)
    return Wire(10, "XZ01", wire)


def _read_bounded(path, maximum):
    with Path(path).open("rb") as source:
        data = source.read(maximum + 1)
    require(len(data) <= maximum, "Sidecar exceeds validation size limit")
    return data


def xz_wire(image, lc=3, lp=1, pb=1, *, bt3_nice=None):
    """Encode one CRC32/LZMA2 stream with a C3-compatible dictionary."""

    options = {
        "id": lzma.FILTER_LZMA2, "preset": 9, "dict_size": XZ_MAX_DICT,
        "lc": lc, "lp": lp, "pb": pb,
    }
    if bt3_nice is not None:
        # Encoder-only choice. Keep the on-device filter and memory limit.
        options.update(mf=lzma.MF_BT3, nice_len=bt3_nice)
    stream = lzma.compress(
        image.data,
        format=lzma.FORMAT_XZ,
        check=lzma.CHECK_CRC32,
        filters=[options],
    )
    return struct.pack("<I", len(image.data)) + stream


def choose(image, caps, mode="auto", paths=(), warn=print, xz_paths=()):
    require(image.product == caps.product, f"Product mismatch: {image.product} / {caps.product}")
    require(len(image.data) <= caps.capacity, "Image exceeds application slot")
    require(mode in ("auto", "full", "raw", "zlib", "delta"), "Unknown mode")
    deltas = []
    if mode in ("auto", "delta"):
        maximum = min(caps.capacity, len(image.data) + XZ_MAX_EXTRA) + 68
        for path in paths:
            try:
                deltas.append(sidecar(_read_bounded(path, maximum), image, caps))
            except (OSError, ValueError, zlib.error) as exc:
                warn(f"{Path(path).name}: {exc}")
        if mode == "delta":
            require(deltas, "No matching delta available")
            return min(deltas, key=lambda item: len(item.data))
        if deltas:
            smallest = min(deltas, key=lambda item: len(item.data))
            # Keep small version bumps fast. An unrelated or extensively
            # relinked build may have a delta larger than a compressed full.
            if len(smallest.data) <= len(image.data) // 8:
                for path in xz_paths if caps.xz else ():
                    try:
                        if Path(path).stat().st_size < len(smallest.data) + 68:
                            candidate = xz_sidecar(
                                _read_bounded(path, len(smallest.data) + 68), image, caps
                            )
                            if len(candidate.data) < len(smallest.data):
                                smallest = candidate
                    except (OSError, ValueError, lzma.LZMAError) as exc:
                        warn(f"{Path(path).name}: {exc}")
                return smallest

    if mode == "zlib":
        require(caps.zlib, "Device does not support ZL01")
        wire = struct.pack("<I", len(image.data)) + zlib.compress(image.data, 9)
        require(len(wire) <= caps.capacity, "ZL01 exceeds application slot")
        return Wire(6, "ZL01", wire)
    choices = [Wire(1, "RAW", image.data)]
    if mode in ("auto", "full") and caps.zlib:
        choices.append(
            Wire(6, "ZL01", struct.pack("<I", len(image.data)) + zlib.compress(image.data, 9))
        )
    if mode in ("auto", "full") and caps.xz:
        valid_xz = []
        maximum = len(image.data) + XZ_MAX_EXTRA + 68
        for path in xz_paths:
            try:
                valid_xz.append(xz_sidecar(_read_bounded(path, maximum), image, caps))
            except (OSError, ValueError, lzma.LZMAError) as exc:
                warn(f"{Path(path).name}: {exc}")
        if valid_xz:
            choices.extend(valid_xz)
        else:
            try:
                choices.append(Wire(10, "XZ01", xz_wire(image)))
            except (ValueError, lzma.LZMAError) as exc:
                warn(f"XZ01: {exc}")
    elif mode in ("auto", "full"):
        for path in xz_paths:
            warn(f"{Path(path).name}: Device does not support XZ01")
    if mode == "auto":
        choices.extend(deltas)
    require(choices, "No supported image encoding available")
    return min(choices, key=lambda item: len(item.data))
