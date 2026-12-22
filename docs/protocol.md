# FastOTA v1 over BLE

All integers are unsigned little-endian. All UUIDs have the form `fbb1000N-29dc-4d46-b1f4-6c527632b45d`, where N is a single hex digit. The advertising name defaults to `FastOTA-C3`. Discover by service UUID and select a specific peripheral. No network or pairing is required by the demo.

| N | Purpose | Method |
|---|---|---|
| 1 | Service | Primary |
| 2 | Control | Write with response |
| 3 | Data | Write without response or with response |
| 4 | Status | Read, notify |
| 5 | Codec | Read ASCII ZL01 if supported |
| 6 | Base | Read DP01 (4 ASCII bytes) followed by 32 bytes of the running image's embedded ESP SHA-256, empty if unavailable |
| 9 | Link | Read 10 bytes, FT01 followed by interval u16 in 1.25 ms, PHY TX and RX u8, RX DLE u16, 0 unknown |
| a | Compact delta | Read 4 ASCII bytes DP02 if supported |
| c | Optional reverse connection | Read ASCII RV01 |
| d | Rendezvous notification | Only on the temporary host service |
| e | Optional XZ | Read ASCII XZ01 |
| b | Product | Read exact ASCII ESP app project name, no NUL. Required. Embedded profiles use fastota_demo. Dedicated loader expects fastota_app |

Subscribe to Status and await subscription, then read Status and capabilities before starting. Status is 20 bytes. Bytes 0–3 are protocol version (1), state, error, window in packets. Bytes 4–7 are cumulative acknowledged wire bytes, 8–11 total wire length, 12–15 capacity of a single application slot (default 0x1f0000), 16–17 maximum data payload excluding its prefix. Byte 18 is the running slot 0 or 1. Byte 19 is 0xc3. Validate product, capacity, chip and digest. Never assume a fixed capacity. States are IDLE 0, HEADER 1, CONFIRM 2, PREPARE 3, RECEIVE 4, VERIFY 5, READY 6 and ERROR 7. Errors 1 through 8 indicate protocol, length, cancelled/disconnected, flash, SHA-256, invalid image, resources and boot selection.

Use a complete ESP-IDF C3 application .bin only. Validate the ESP image magic e9, u16 chip ID 5 at offset 12, 1..16 segments at byte 1, the first segment descriptor magic 0xabcd5432 at byte offset 32, NUL-terminated version at 48 and project at 80 (32-byte fields). Verify segment lengths, XOR checksum and embedded hash. The example uses 4 MiB flash. A signed or encrypted file requires a product-specific integration.

1. Send exactly 20 bytes `mode:u8, wire_length:u32, sha256(target)[0:15]`, then 18 bytes `02, sha256(target)[15:32]`. The digest covers the entire original .bin including its appended hash. Modes 1, 6, 7 and 8 select raw, ZL01, DP01, DP02. Set bit 7 of the first command only when FT01 was read successfully. Show the first 16 uppercase hex characters of the target digest to the operator. A fresh physical button press on the board authorizes the update. Wait up to 150 s for RECEIVE. Never transmit data before RECEIVE.
2. In RECEIVE, send packets in order. FT01 prefix is a one-byte sequence beginning at zero, wrapping modulo 256. Legacy prefix is a four-byte absolute wire offset. Limit payload to the smaller of Status payload and the negotiated ATT write maximum minus prefix length. Default MTU 247 yields 243 FT01 payload bytes. Hold at most min(Status window, 64 FT01 or 32 legacy) packets whose end is above the cumulative ACK. Obey OS backpressure. Delayed cumulative notifications cannot retract credits or acknowledge unsent data. Poll Status when notifications stall. A missing, duplicate or reordered packet fails the session. Restart after error or disconnect. Never resend an uncertain write.
3. After cumulative ACK equals wire length send single byte 03 once. Wait up to 30 s for READY after VERIFY. READY means written, verified and selected. First-boot self-test and rollback are separate. Optional single byte 05 requests immediate reboot after READY, otherwise reboot in 8 s. Single byte 04 cancels before commit. Never report a disconnected device as a successful update.
4. Raw wire equals the target. ZL01 is `target_size:u32, zlib(target)` (RFC 1950, single stream). DP01 and DP02 are `target_size:u32, base_hash[32], zlib(records)`. A release sidecar is `DP01 or DP02 (ASCII), sha256(target)[32], sha256(wire)[32], wire`, conventionally named `app.<first16hex-of-base>.dp` or `.dp2`. Select only a matching full base identity, target size and both digests. Prefer a matched small sidecar, otherwise choose the shortest supported full encoding, with raw fallback. Never send the 68-byte sidecar header.
5. Each record contains `source:u32, count:u16`, then count bytes. Source 0xffffffff is literal. Other sources are offsets into the active base image, where the supplied byte differences are added modulo 256. DP02 additionally allows an exact COPY record with bit 31 set (other than 0xffffffff), source in the low 31 bits, and **no bytes** after the count. Count is 1..65535. Maximum 8192 records. Check every source and destination bound. Never write the running slot. Complete, exact output and final readback are mandatory.

### Acknowledgements and interruption

The cumulative ACK is a flow-control credit. A compressed stream or a
buffered FT01 raw stream can be acknowledged while part of it is still
staged in the receive FIFO. The
receiver reserves space for a full flight of packets. It withholds the
last byte until reconstruction, writing and immediate readback have all
completed. Only READY indicates final readback, image validation and slot
selection. After an interrupted session always restart from byte zero.
The device compares already matching sectors again before skipping them.

As of v1.1, the normal data callback reads the prefix from the NimBLE
mbuf and copies each payload byte once into the flash writer or decoder
queue. A fragmented header uses at most four temporary bytes. The
callback never erases flash, waits for a write, or retains a host mbuf.
For large FT01 raw images the writer can attach another 16 KiB bank
(32 KiB with MTU 498) once at least 6 KiB is waiting and live data fits
in one ring turn. The extra bank is optional and leaves 24 KiB of heap
headroom at the allocation check. Either bank can supply the writer
directly. Credits never decrease. A failed allocation keeps normal
write-and-readback flow control. Minimal disables the additional bank.

The local USB line `fbl` belongs to the embedded/minimal demo, outside
this GATT protocol. No new remote command, automatic approval or change
to the wire format is required.

## Default selection

The user selects the original application `.bin`. Senders negotiate capabilities before BEGIN. Auto mode can reuse a validated `.fxz` or prepare a compatible XZ01 or ZL01 stream from the application in memory. The original size and digest are always those of the uncompressed image. Prefer a matching small delta when provided. Use RAW on a legacy receiver or if no full codec saves bytes. Explicit delta-only mode must fail before BEGIN if there is no usable patch. Never infer support from a version number, an advertisement or a matching filename.

## XZ01 compressed full image

Read characteristic `fbb1000e-29dc-4d46-b1f4-6c527632b45d`. Its exact four-byte value `XZ01` permits BEGIN mode 10 (0x0a, or 0x8a with FT01). The wire is little-endian target_size:u32 followed by one XZ stream using LZMA2 only, CRC32, dictionary at most 2 MiB. No BCJ or delta filter, stream padding or concatenation. The firmware uses only already verified output in its own inactive slot as long history. It does not require a particular old image. Keep the original application .bin as the source of the expected hash.

A prepared .fxz sidecar contains ASCII XZ01, SHA-256 of the complete target (32 bytes), SHA-256 of the entire wire including the length (32 bytes), then wire. Verify both hashes, length, XZ signature, CRC32 stream flag and slot bound before BEGIN. Never send the 68-byte header. The device verifies decodability and final output. A precomputed sidecar can be generated by `python3 tools/compress.py app.bin`. A client may generate the equivalent directly. Prefer a smaller valid DP02 or DP01 for matching versions. Auto/full can choose the shortest negotiated full encoding, with ZL01 or raw fallback before BEGIN. Never retry with a different codec after accepting BEGIN without a fresh session and physical approval.

## RV01 optional reverse connection

Read characteristic `fbb1000c-29dc-4d46-b1f4-6c527632b45d` and require ASCII RV01. While the selected peripheral is IDLE and subscribed, the client publishes a fresh random 128-bit service UUID with a single Notify characteristic `fbb1000d-29dc-4d46-b1f4-6c527632b45d`. Advertise that service and write Control 09 followed by the 16 bytes of its UUID in network order. After the write response the board closes the first link, scans for this UUID, connects and subscribes. The host reattaches to the same identified board, re-discovers all characteristics and starts from IDLE. GATT roles stay unchanged. The board reverts to ordinary advertising after a failed rendezvous. The rendezvous is for routing, not authentication. Physical approval is still required.
