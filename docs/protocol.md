# FastOTA v1 over BLE

Integer fields use unsigned little-endian encoding. UUIDs use `fbb100NN-29dc-4d46-b1f4-6c527632b45d`, with the hex ID padded to two digits. The advertising name defaults to `FastOTA-C3`. Discover by service UUID and select a specific peripheral. No network or pairing is required by the demo.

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
| f | Optional erase planning | Read ASCII PE01 |
| b | Product | Read exact ASCII ESP app project name, no NUL. Required. Generic embedded uses fastota_demo, dedicated uses fastota_app, RB01 demo uses fastota_xmcd |
| 11 | Optional RB01 | Read the 67 or 99 byte capability snapshot below, with one extra byte after the RF01 switch |
| 12 | Optional RF01 | The read-only UUID identifies channel-map support |
| 13 | Optional BF01 | The read-only UUID identifies the combined XZ01 header and ordered finish |
| 14 | Optional BF02 | Read-only marker for the same operation on 128 to <512 KiB XZ01 payloads |

Subscribe to Status and await subscription, then read Status and capabilities before starting. Status is 20 bytes. Bytes 0–3 are protocol version (1), state, error, window in packets. Bytes 4–7 are cumulative acknowledged wire bytes, 8–11 total wire length, 12–15 capacity of a single application slot (default 0x1f0000), 16–17 maximum data payload excluding its prefix. Byte 18 is the running slot 0 or 1. Byte 19 is 0xc3. Validate product, capacity, chip and digest. Never assume a fixed capacity. States are IDLE 0, HEADER 1, CONFIRM 2, PREPARE 3, RECEIVE 4, VERIFY 5, READY 6 and ERROR 7. Errors 1 through 8 indicate protocol, length, cancelled/disconnected, flash, SHA-256, invalid image, resources and boot selection.

Use a complete ESP-IDF C3 application .bin only. Validate the ESP image magic e9, u16 chip ID 5 at offset 12, 1..16 segments at byte 1, the first segment descriptor magic 0xabcd5432 at byte offset 32, NUL-terminated version at 48 and project at 80 (32-byte fields). Verify segment lengths, XOR checksum and embedded hash. The example uses 4 MiB flash. A signed or encrypted file requires a product-specific integration.

1. For the standard two-write handshake, send exactly 20 bytes `mode:u8, wire_length:u32, sha256(target)[0:15]`, then 18 bytes `02, sha256(target)[15:32]` or the negotiated PE01 extension below. The digest covers the entire original .bin including its appended hash. Modes 1, 6, 7 and 8 select raw, ZL01, DP01, DP02. Set bit 7 of the first command only when FT01 was read successfully. Show the first 16 uppercase hex characters of the target digest to the operator. A fresh physical button press on the board authorizes the update. Wait up to 150 s for RECEIVE. Never transmit data before RECEIVE.
2. In RECEIVE, send packets in order. FT01 prefix is a one-byte sequence beginning at zero, wrapping modulo 256. Legacy prefix is a four-byte absolute wire offset. Limit payload to the smaller of Status payload and the negotiated ATT write maximum minus prefix length. The embedded FT2 profile requests MTU 498 for up to 494 FT01 payload bytes. MTU 247 yields 243 payload bytes. Hold at most min(Status window, 64 FT01 or 32 legacy) packets whose end is above the cumulative ACK. Obey OS backpressure. Delayed cumulative notifications cannot retract credits or acknowledge unsent data. Poll Status when notifications stall. A missing, duplicate or reordered packet fails the session. Restart after error or disconnect. Never resend an uncertain write.
3. Except for negotiated [BF01](#bf01-for-large-xz01-images) or [BF02](#bf02-for-medium-xz01-images) transfers, wait for cumulative ACK to equal wire length before sending byte 03 once. Wait up to 30 s for READY after VERIFY. READY means written, verified and selected. First-boot self-test and rollback are separate. Optional single byte 05 requests immediate reboot after READY, otherwise reboot in 8 s. Single byte 04 cancels before commit. Never report a disconnected device as a successful update.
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

For compressed streams with extra FIFO space, the host task also grants
credits when at least 32 packets and 4096 bytes await acknowledgement.
Only accepted bytes are credited, and a full window stays reserved. The
last-byte rule above applies even during a long erase.

For a partial final 64 KiB XZ group with more than 32 KiB remaining,
the receiver may use one block erase if at least eight sectors are dirty,
a changed sector needs erasing, the group fits in the inactive slot, and
all whole sectors beyond the declared image are blank. Otherwise it uses
sector erases. The first sequential write and all independent checks remain.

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

## FT2 cumulative progress

FT2 is a build revision. The DATA format and sequence numbers still use FT01.
With `CONFIG_FASTOTA_BATCH_ACK`, FT01 compressed full transfers of at least
64 KiB on the wire at MTU 487 or above report progress after 12 KiB, 155 ms
or 24 ms without a packet, whichever comes first. Other FT01 transfers use
4 KiB, 40 ms or 12 ms idle. The host task evaluates these thresholds on its
next poll. Explicit status reads, retries, state changes and the final credit
remain available without waiting for a batch. Minimal builds keep the old
notification schedule. Generic builds finish with a full flash reread and IDF checks.
The optional RB01 receiver overlaps readback with reception as described below.

## PE01 erase planning

Read characteristic `fbb1000f-29dc-4d46-b1f4-6c527632b45d` on the connection used for BEGIN.
If `PE01` was read directly or negotiated via RB01, the target is at least 65536 bytes, the encoding is ZL01 or XZ01, and one acknowledged write can carry 134 bytes, the sender may append `target_size:u32, target[0:112]` to the second control command. The size excludes compression framing. This extension does not change the wire length, SHA-256, DATA or ACK offsets. Otherwise keep the original 18 bytes. Older clients continue to work. PE01 requires a receiver built with the XZ feature.

The receiver checks the preview and slot capacity before asking for physical confirmation. By default, after approval, PREPARE checks the first 64 KiB of the inactive application slot and erases it if dirty. During reception the poll task prepares the next block when at most 32 KiB of prepared space remains. With FT2 and qualified flash auto-suspend, XZ01 can instead prepare a block at up to 160 KiB remaining after the first 64 KiB has been written, if the decoder has no pending output and at most 2 KiB of input is queued. Each decoder slice is bounded to 32 KiB. An all-FF range needs no further erase. The last range rounds up to a sector. XZ may group a dense tail into one 64 KiB operation if every extra sector is blank and within the slot. Flash operations serialize, and BLE buffering depends on controller capacity and flash suspend support. The write path refuses to pass the prepared boundary. The actual decoded size and header must match the preview before the first program operation. Final image validation and selection are unchanged.

Encrypted or unmapped targets cannot use the blank check. Standard write rules apply where the codec supports fallback. PE01 can destroy the previous contents of the inactive slot after approval even if a transfer is later cancelled. Keep the current application valid. Do not erase the fallback slot at idle. Use `CONFIG_FASTOTA_PREERASE_ALL=y` only to evaluate completing all erases before RECEIVE. Use `TEST_PREERASE_ALL=1 sh tests/receiver/run.sh` for that host test.

### Optional local authorization during CONFIRM

A trusted maintenance task can call `fastota_preerase(shown_digest)` after taking a CONFIRM snapshot. It must explicitly accept losing the inactive image. This local API checks that the active slot is selected and VALID, that its base identity was obtained and that the digest matches the pending PE01 session. A connection, subscription, RV01 switch, incomplete header or legacy command alone cannot start this operation. A successful call authorizes erase only. Polling prepares a block at a time while CONFIRM remains visible. Once the operator approves, RECEIVE uses the same handle and only the unfinished ranges are prepared ahead. Cancellation, timeout and disconnect retire the handle without selecting the target. No progress survives reset.

The embedded demo can call this API automatically with `CONFIG_FASTOTA_PREERASE_ON_HANDSHAKE=y` in a controlled maintenance environment. This setting defaults off. It deliberately permits a nearby sender with a plausible header to invalidate the backup before physical approval. The preview and SHA-256 are not sender authentication. Keep it disabled on unattended or untrusted sites. The demo does not grant this authorization in watchdog recovery or the dedicated loader. The physical button still approves the complete digest before data reception and boot selection.

## XZ01 compressed full image

Read characteristic `fbb1000e-29dc-4d46-b1f4-6c527632b45d`. Its exact four-byte value `XZ01` permits BEGIN mode 10 (0x0a, or 0x8a with FT01). The wire is little-endian target_size:u32 followed by one XZ stream using LZMA2 only, CRC32, dictionary at most 2 MiB. No BCJ or delta filter, stream padding or concatenation. The firmware uses only already verified output in its own inactive slot as long history. It does not require a particular old image. Keep the original application .bin as the source of the expected hash.

A prepared .fxz sidecar contains ASCII XZ01, SHA-256 of the complete target (32 bytes), SHA-256 of the entire wire including the length (32 bytes), then wire. Verify both hashes, length, XZ signature, CRC32 stream flag and slot bound before BEGIN. Never send the 68-byte header. The device verifies decodability and final output. A precomputed sidecar can be generated by `python3 tools/compress.py app.bin`. A client may generate the equivalent directly. Prefer a smaller valid DP02 or DP01 for matching versions. Auto/full can choose the shortest negotiated full encoding, with ZL01 or raw fallback before BEGIN. Never retry with a different codec after accepting BEGIN without a fresh session and physical approval.

## RV01 optional reverse connection

Read characteristic `fbb1000c-29dc-4d46-b1f4-6c527632b45d` and require ASCII RV01. While the selected peripheral is IDLE and subscribed, the client publishes a fresh random 128-bit service UUID with a single Notify characteristic `fbb1000d-29dc-4d46-b1f4-6c527632b45d`. Advertise that service and write Control 09 followed by the 16 bytes of its UUID in network order. After the write response the board closes the first link, scans for this UUID, connects and subscribes. The host reattaches to the same identified board, re-discovers all characteristics and starts from IDLE. GATT roles stay unchanged. The board reverts to ordinary advertising after a failed rendezvous. The rendezvous is for routing, not authentication. Physical approval is still required.

## RB01 Android preview

The read-only characteristic `fbb10011-29dc-4d46-b1f4-6c527632b45d` is optional. Subscribe to Status first. A valid RB01 snapshot advertises RV01, FT01, ZL01, DP02, XZ01 and PE01. Without RB01, use the individual capability reads and never append the interval byte.

| Offset | Contents |
|---:|---|
| 0 | Four ASCII bytes `RB01` |
| 4 | The original 20-byte Status, including the C3 marker |
| 24 | The original 10-byte FT01 link report |
| 34 | Product name, 1–31 printable ASCII bytes padded with NULs to 32 bytes |
| 66 | 0 for no base, 1 for the following 32-byte base digest |
| 67 | Optional embedded ESP digest as in DP01. Total length must be 67 or 99 bytes |

For a selected IDLE board the Android sender can use the RV01 procedure with an 18-byte control write, `09 || random UUID in network order || 06`. The last byte requests an initial 7.5 ms interval. An ordinary 17-byte RV01 request still uses 8.75 ms. Require a successful switch response, closure of the first GATT, and a valid notification subscription from the selected peer on the random service. The last two events may arrive in either order. Re-read RB01 before BEGIN. Reject a changed product, slot, capacity, base or busy receiver. If the phone cannot advertise, direct mode is available before requesting the switch. Once the write has been attempted, resolve a failed handoff by reconnecting from scratch.

The Android bulk profile keeps the C3 controller’s original event-length policy. The C3 checks each interval before requesting the next one (15, 25, 32.5 and 37.5 ms). With RF01 and BF01, an explicit preflight request can move the first two steps into the idle time before BEGIN. The remaining steps require a reverse XZ01 full transfer with FT01, at least 512 KiB **on the wire**, ATT MTU 498, RX DLE 251 and 2M in both directions. If the controller accepted the second request but the interval is still 15 ms after one second, the C3 can request 25 ms once more. It stops on another timeout, an unexpected interval at timeout or repeated local rejection. This never replays DATA or Control writes. The receiver requests 7.5 ms for the last 32 KiB or sustained rates below 85 kB/s while the writer has room. It keeps receiving with whatever interval the controllers negotiate.

Separately, an approved PE01 full XZ01 image of at least 512 KiB **uncompressed**, with an appended hash and a mapped, unencrypted target with 4 KiB sectors, can start receiving before the first erase. Writes stay behind the erase boundary. Each chunk is compared with flash. A second SHA-256 reads the partition behind the writer and finishes in VERIFY. A debugger or unavailable secondary hash context triggers the full final reread. On the qualified bulk profile the receiver releases the empty OTA handle after IDF checks the running slot and rollback state. It then uses bounded partition writes. Only after both hashes match, the exact image length and the embedded digest agree, and the session is still current can it call [esp_ota_set_boot_partition](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32c3/api-reference/system/ota.html). That IDF function verifies the full image before changing the boot record. This avoids the identical full pass that an additional esp_ota_end would perform. A failed IDF validation cannot produce READY. Standard OTA handles remain in use for other profiles, secure boot, signed applications, flash encryption, anti-rollback or a debugger at preparation. The decoder tries a 32 KiB hot dictionary and falls back to 16 KiB.

On a qualified bulk receiver with automatic flash suspend and batched ACKs, a BF01 or BF02 transfer that meets those PE01 conditions may start the first 64 KiB erase after confirmation, the installation guard and a successful RECEIVE notification submission. The phone can send the first packets during that operation. With no DATA, subsequent polls make no further erase progress. Link preparation and file selection alone do not erase the slot. If cancellation arrives during an erase, the active slot remains selected and the inactive block may already have changed.

## BF01 for large XZ01 images

Both peers must support the optional BF01 extension. Discover the read-only characteristic `fbb10013-29dc-4d46-b1f4-6c527632b45d` (value `BF01`). Android uses it on the verified reverse connection for an FT01 XZ01 image with at least 524,288 wire bytes, a valid PE01 preview and ATT MTU ≥157. Shorter images can use BF02 when negotiated. Otherwise use the standard two writes and finish after the last ACK.

1. Send one 154-byte acknowledged Control write. Byte 0 is `0x8B`. Bytes 1–19 are the original `0x8A` header after its mode byte. Bytes 20–153 contain the entire PE01 second header beginning with `0x02`. The receiver checks the preview and requests local confirmation as usual. Wait for RECEIVE before DATA.
2. After the last DATA write completes locally, the sender can submit a single ordered `03` without waiting for the last notification. Never retry uncertain writes. An early or duplicate request fails during reception. If all bytes are in the FIFO, the receiver holds the request until decompression finishes and the final ACK becomes valid. Cancellation and disconnect while pending invalidate the session.
3. If the sender fills its window with data remaining and no credit advances for 300 ms, Android can read Status once before the normal 850 ms recovery poll. It never overlaps another GATT operation, enlarges the advertised window or resends a packet.
4. This changes no credits. The phone advances its final progress only on the full wire acknowledgement. A queued request, a write response and VERIFY all precede success. Require a matching READY, full length, full ACK, correct slot and zero error. Keep the 30 s verification timeout relative to sending `03`, even if the last ACK has yet to arrive.

## BF02 for medium XZ01 images

For **131,072 through 524,287 wire bytes**, Android checks for both BF01 and BF02 on the initial and return connections. BF02 has the read-only UUID `fbb10014-29dc-4d46-b1f4-6c527632b45d` and value `BF02`. The wire length includes the four-byte target size and excludes the external 68-byte sidecar header.

Use `0x8C` in byte 0 of the 154-byte BF01 write. The FT01, XZ01, PE01, MTU, confirmation, ordered finish and READY requirements above also apply. BF02 keeps the existing interval policy for shorter transfers. The board rejects either combined command outside its own size range. If a marker is missing or the MTU is too small, use the two standard writes. Never retry a submitted command as a different mode.

### Optional connection power

`CONFIG_FASTOTA_RV_TX18` is off by default. When enabled explicitly on an RF-qualified board, it requests +18 dBm only for the return connection selected by a BF01 preflight hint (0xB0–0xB3). The request happens after subscription to the temporary peer. A controller that refuses it keeps its existing setting. It never changes phone power, advertising power or the global controller default. The request can apply before the user chooses an image, including when they later pick a small image. The image version has the suffix `-p18-rv-xmcd`. A requested power level or controller readback does not measure radiated power.

## RF01 preflight for Android

The optional read-only characteristic `fbb10012-29dc-4d46-b1f4-6c527632b45d` identifies RF01. It requires the single-connection RB01 profile and exclusive ownership of the BLE controller. Keep ESP-IDF's native channel assessment enabled. The Android app can start the reverse handoff when the user selects a board with acceleration enabled. Firmware selection and local compression can proceed concurrently. Only an explicit start can submit the image. The receiver stays idle until BEGIN, with the normal approval and A/B safeguards.

On the first connection the C3 reads the phone's channel map locally at most once per 400 ms. There are no test writes. When RF01 is present, send the 18-byte short-interval switch request followed by one byte, `0xA0 + profile`. When the first link also advertises BF01, `0xB0 + profile` additionally requests the first two interval steps before BEGIN. This form has the same 19-byte length. Android checks for BF01 again before using the combined header. Profile 0 uses the controller defaults. Profiles 1, 2 and 3 avoid LE data channels 12–28, 0–16 or 20–36 respectively. These are inclusive BLE indices. A partial phone map with at least 20 usable channels takes precedence. A narrower phone map is not copied. A failed command leaves the current controller policy in place.

The host applies at most one hint after the first disconnect and before the reverse connection. It does not run a timed probe or change the host classification during an update. The BLE controller can still hop and perform its own assessment. After disconnect the host requests the default 37-channel classification again. Repeated changes on the same live connection can leave only the intersection of the requested sets.

Only a 19-byte RF01 request extends the reverse RB01 read. Its final byte reports the map actually read back by the controller (0 through 3, or 255 for a different map or a read error). The first snapshot and legacy 17/18-byte requests keep their existing lengths. The phone still checks the complete original and reverse target before BEGIN.

On a fresh install the phone suggests profile 0. It records data-phase speed only after a complete READY for a reverse XZ01 transfer of at least 768 KiB on the wire with 2M both ways, DLE 251 and MTU ≥498. A local board key, a timestamp and four rates are kept in private application preferences. The first timed sample initializes each rate. Further samples weight the previous estimate at 75% and the new sample at 25%. An ordered finish seen only at READY is excluded because it includes validation time. Comparisons expire together after seven days. A slower default can lead to a different suggestion on a future ordinary update. A profile must improve the reference by more than 2.5 kB/s to win. No update is initiated or repeated for calibration.

## Product conditions

[Optional local policy](conditions.md#english) uses the existing Status error byte. Codes 9–14 mean unknown or stale inputs, motion, disallowed power mode, insufficient energy, busy and fault respectively. A refused signed entry keeps the application running. Read Status on the same connection if it stays up. Refusal at installation or slot selection ends the session in ERROR. Resolve the condition and start a fresh request. READY still means the boot slot was selected. A product may defer the software reset while keeping READY. Never infer a successful first boot from READY. No DATA format, MTU, credit or ACK changes.

The monitor task may revoke an active request with a local token. A revocation that arrives after selection starts latches a reset hold. Command 05 and the ordinary reboot timer cannot clear it. Only a fresh local release in READY followed by a successful reboot check permits software restart. Tokens and release commands are never exposed over GATT.

## Optional SG01 handoff

[Provisioning and operating limits](signed-entry.md). Only locally provisioned embedded builds add the acknowledged read/write characteristic `fbb10010-29dc-4d46-b1f4-6c527632b45d`. Standard builds omit it. In listener mode regular CONTROL and DATA writes are rejected.

1. Read `SG01` plus a 16-byte random challenge generated on connection. Check the selected device ID, project, active slot and capacity.
2. Sign the exact 52 bytes `SG01 || challenge || SHA256(app.bin)` with ECDSA P-256 and SHA-256. Send `SHA256(app.bin) || r || s` with 32-byte big-endian r and s. Each of six acknowledged writes has a one-byte index (0 through 5) and 16 bytes of this 96-byte payload. Complete the sequence within five seconds on the same connection. An ATT response acknowledges a fragment only.
3. The application verifies outside the BLE callback. After allowing 300 ms for the ATT response it checks the connection, running and selected slot and local conditions before retaining the ticket and restarting. A disconnected or replaced session cannot arm the request. A handoff polled at least five seconds late is rejected. Only a matching software reset consumes the request. The loader checks the signature again. Reconnect to the same ID and read `FB01` plus the original challenge before BEGIN. A manual loader returns 20 zero bytes. The challenge is public.
4. Complete both header writes within 90 seconds of grant creation. Only an exact 32-byte digest match may enter PREPARE automatically. A mismatch, expiry or disconnect consumes the grant. A new manual transfer requires a fresh press. All normal data checks, readback and boot checks still apply.
