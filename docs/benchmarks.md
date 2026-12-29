# How fast is FastOTA?

[Results as CSV](../bench/results) · [Recalculate earlier results](../bench/report.py) · [Installation](installation.md)

The fastest ESP32-C3 BLE OTA configurations **in our tests** depend on the image, the inactive slot and the peer. A single peak number hides all three. The following is an instrumented, single-board engineering benchmark. It does not establish a world record.

## Android and macOS full updates

**Android completed all five 1.99 MB full updates in under 12 seconds.** These measurements use an optimized bench receiver on a single ESP32-C3 with XMC-D flash. The [RB01 preview](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.1) ports the optimizations to a demo that requires a button press. These are measurements of the original bench build. The [poster](images/fastota-esp32-c3-super-mini.png) pairs an ESP32-C3 Super Mini illustration with [ten hardware measurements](../bench/results/ble-full-android-macos.csv).

| Firmware | Original → XZ01 | Sender | Runs | BEGIN → READY | Transfer (kB/s) | Effective (kB/s) | Connect → READY |
|---|---:|---|---:|---:|---:|---:|---:|
| Real app | 676,752 → 344,788 B | Android | 1 | **3.811 s** | 96.91 | 90.47 | 5.872 s |
| Real app | 676,752 → 344,788 B | macOS | 1 | **3.735 s** | 97.84 | 92.31 | 5.718 s |
| App + 4 PNGs | 1,987,472 → 1,550,184 B | Android | 5 | **11.749 s** | 138.48 | 131.94 | 13.995 s |
| App + 4 PNGs | 1,987,472 → 1,550,184 B | macOS | 3 | **16.494 s** | 96.97 | 93.98 | 18.390 s |

For repeated runs, each column shows the median. Transfer rate divides compressed bytes by RECEIVE → FINISH time. Effective rate divides the same bytes by BEGIN → READY time. Both use 1,000 bytes per kB and are rounded from the measured milliseconds. **139.03 kB/s** was the highest single-run average during data transfer.

The five large-image Android runs took 11.956, 11.758, 11.702, 11.714 and 11.749 s. The phone retried the initial connection once in two runs, before BEGIN. The last column includes those retries. Each platform sent identical prepared XZ01 payloads over BLE without delta patches or Wi-Fi.

The vivo V2301A started at 7.5 ms. For the large image the C3 requested longer connection events in stages. The Mac used 8.75 ms throughout. The receiver automatically accepted only preselected images. The inactive slot was filled with `0xA5` before each run. READY includes decoding, erase, writing, readback, image verification and boot selection. USB verification matched the target image and the new slot record in every run. These tests ended before reboot and did not validate trial boot or rollback.

### 中文实测说明

同一块 ESP32-C3 使用 XMC-D Flash 和优化版台架接收程序。[RB01 预发布版](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.1)移植了这些优化，保留实体按键确认。下列数据来自原台架程序，预发布包未复测。图中是 ESP32-C3 Super Mini 示意渲染。安卓和 Mac 对两种固件分别发送相同的 XZ01 整包，全程只用蓝牙，不使用差分。

- **真实固件**从 676,752 字节压缩到 344,788 字节。各测 1 次，安卓 **3.811 秒**，Mac **3.735 秒**。
- **测试固件**在同一应用中加入 4 张 PNG，从 1,987,472 字节压缩到 1,550,184 字节。安卓 5 次为 11.956、11.758、11.702、11.714 和 11.749 秒，中位数 **11.749 秒**。Mac 3 次的中位数为 **16.494 秒**。
- **速度口径**按压缩字节数计算，1 kB 为 1,000 字节。传输速度计 RECEIVE 到 FINISH，有效速度计 BEGIN 到 READY。多次测试按列取中位数。图中的 **139.03 kB/s** 为最快一轮的传输均速。
- **计时范围**包含解压、擦写、回读、镜像校验和选区。安卓大包有两次在 BEGIN 前各重试了一次初连。从首次连接请求算起，5 次的中位数为 **13.995 秒**。

每轮先将备用区预填为 `0xA5`。台架只自动确认预先核准的镜像。10 次写入均通过 USB 独立复核。本轮未验证试启动和回滚。下方是其他版本的历史测试，计时口径另列。

## Test boundary

The following setup applies to the earlier benchmarks below.

A Mac with Apple M4 and macOS 27.2 sent a complete IDF app or its encoded representation to one ESP32-C3 revision 0.4 with 4 MiB flash (JEDEC `46 40 16`). ESP-IDF v6.0.2, 160 MHz CPU, DIO 80 MHz, no Wi-Fi transport. On RV01 the C3 initiated the BLE link. The host still wrote GATT data to the C3. The measured connections used 2M PHY in both directions, Data Length Extension of 251 octets, 8.75 ms connection interval, 64 in-flight FT01 frames and a one-byte sequence number. The ordinary direct connections used 15 ms.

- **BEGIN → READY** is a host monotonic interval including the two headers, approval transition, preparation, delivery, reconstruction, erases, writes, per-block readback, a separate full-range readback and SHA-256, IDF image verification, exact length and boot selection. Discovery, connection, offline encoding and reboot are separate. Lab receivers accepted only preselected fixture digests to remove human timing. Release firmware requires fresh physical approval. Time spent waiting for that press will appear in your BEGIN time.
- **RECEIVE → READY** excludes confirmation and initial preparation. **BEGIN → VALID** additionally includes restart and the new image's health test. The alternating test also reports process launch to VALID. READY alone is insufficient to establish a healthy new application.
- **Wire rate** divides the encoded bytes by the board time between first and last DATA callbacks. This metric slightly overstates the rate of short transfers. It excludes packet prefixes and the 68-byte host-only sidecar header. The reconstructed image rate can be much higher. One KiB is 1,024 bytes. One kB/s is 1,000 bytes per second.
- USB installed the isolated fixture, selected the starting state between independent trials, observed startup and verified flash. All timed firmware bytes went over Bluetooth. In alternating tests no USB write or re-selection occurred between updates. No shipping firmware contains a test authorization list.

## v1.1 application update with automatic compression

The sender received only the actual application `.bin` from the embedded release archive. There was no filler, special lookup table, base patch, prepared XZ file, or explicit codec flag. Before each transfer the inactive slot contained the previous embedded v1.0.0 app (371,424 bytes). The receiving firmware was the generic embedded profile, with timing instrumentation and approval restricted to these exact targets. The tested build used a 247-byte MTU and did not enable flash auto-suspend.

| Target | Mac connection | Original | Sent | BEGIN → READY, seconds | Median |
|---|---|---:|---:|---|---:|
| embedded | direct, 15 ms | 372,896 B | 212,448 B | 5.009 / 4.884 / 4.995 | **4.995 s** |
| embedded | RV01, 8.75 ms | 372,896 B | 212,448 B | 3.121 / 3.043 / 3.127 | **3.121 s** |
| minimal | RV01, 8.75 ms | 348,976 B | 197,916 B | 2.920 | one trial |

Every trial reached VALID after restart and matched independent USB verification of the full application. The [seven individual records](../bench/results/v1.1-app.csv) include connection, compression and flash timings. The installed receiver determines available codecs. The minimal image can be sent via XZ01 *to an embedded receiver*. Once minimal is running, subsequent full transfers use ZL01 or RAW and use a direct connection.

The sender prepared XZ01 locally. In the three embedded RV01 runs, compression and planning took 87.9–89.0 ms, with only 0.2 ms still visible after the final capability read. The handoff overlapped this work. From a request to connect to READY, median elapsed time including setup was 6.439 s direct and 5.449 s with RV01. This interval still excludes discovery, waiting for a person and first-boot self-test. Application contents, receiver, flash and radio conditions matter. The data does not establish a universal five-second limit.

## v1.1 receiver and recovery

| Profile | Binary size | Contribution of libfastota.a to the ELF | Slot |
|---|---:|---:|---:|
| embedded | 372,896 B | 21,495 B | 1,984 KiB |
| minimal | 348,976 B | 12,188 B | 1,984 KiB |
| dedicated FBL | 370,608 B | 20,846 B | 384 KiB TEST |
| dedicated application | 123,680 B | app links the watchdog guard directly | 1,792 KiB |

Sizes refer to the local ESP-IDF builds distributed with this release. Rebuilding may change binary contents. The archive contribution excludes the BLE stack, SDK, application and other libraries.

The shipping embedded and minimal apps were booted on the C3. The local `fbl` command entered maintenance, malformed lines were ignored and the receiver would not leave CONFIRM without local approval. In separate [task watchdog fault injections](../bench/results/v1.1-watchdog.csv), five watchdog reboots invalidated the current slot and switched to a verified sibling in each direction. With a missing, corrupt, or already invalid sibling, the application entered recovery. The host tests cover reset classification and counter boundaries. Results apply after startup reaches the guard.

## v1.1 radio and synthetic stress tests

[Nine RAM-only transfers](../bench/results/v1.1-radio.csv) sent 1,939,456 B each with sequence checking and no flash work. There were zero sequence errors. Median throughput including the sequence byte was 93.653 kB/s. The fastest run was 94.760 kB/s with 488-byte ATT values. This is a measurement of one peer and controller pair. It is not the PHY bit rate.

The [generic](../bench/results/v1.1-generic.csv) and [qualified XMC-D](../bench/results/v1.1-xmc-d.csv) runs each contain three trials per workload, 24 total. All 24 restarted into a confirmed image and matched USB readback. These 1,894 KiB stress targets are synthetic. The prepared compressed code stream was 774,368 bytes. The highly repetitive table stream was 296,924 bytes. The DP02 streams were 43,860 and 44,254 bytes respectively because the bases differed.

| Starting state → target | Generic median | XMC-D median |
|---|---:|---:|
| Tables → high entropy, RAW | 24.077 s | 22.756 s |
| High entropy → code, XZ01 | 11.966 s | 10.008 s |
| Blank → repetitive tables, XZ01 | 4.877 s | 5.023 s |
| Related code → small change, DP02 | 2.107 s | 2.204 s |

For XMC-D RAW the median DATA rate was 88.452 kB/s. On compressed streams a slow input link can leave the decoder idle. A fast burst can also get ahead of decode and flash work. Erase, program and decoding timers overlap the transfer interval, so adding their numbers to the radio time would count work twice. The independent final scan and selection still happen after reconstruction.

## Earlier v1.0 release candidate

All sections below describe earlier builds and are retained for comparison. The v1.1 CSV files and measurements above describe the current release.

The reference series below informed the changes. The release candidate uses separate XZ and DEFLATE workspaces. On the qualified flash profile it also permits aligned 64 KiB erases during RAW. These trials used the shipping receiver logic with lab counters and narrow test-image authorization. The four demo controls per profile used the actual release images as targets. Every one of the 48 matrix trials reached VALID and matched the target on independent USB verification.

| 1,894 KiB target | Data already in destination | Generic, median of 3 | XMC-D, median of 3 |
|---|---|---:|---:|
| RAW entropy | lookup tables | 24.821 s | **23.972 s** |
| XZ01 code | entropy | 11.928 s | **10.264 s** |
| XZ01 tables | blank | **4.865 s** | 4.989 s |
| DP02 forward | code | **2.116 s** | 2.210 s |
| DP02 forward | blank | **3.680 s** | 3.708 s |

[Generic release data](../bench/results/release-generic.csv) · [Qualified flash release data](../bench/results/release-xmc-d.csv) · [Second 16-update boot sequence](../bench/results/continuous.csv)

The RAW and full XZ streams are identical across profiles. DP02 depends on the exact sender-side copy of the running image and used 41,825 bytes on generic and 42,696 bytes on XMC-D. For code over an occupied destination the three release XMC-D times were 10.264, 10.159 and 10.348 s. The fastest RAW trial delivered 1,939,456 bytes between the first and last callbacks in 23.093 s, about 84.0 kB/s. An earlier receiver reached 85.43 kB/s for a 774,368-byte transfer. A target-size-over-time number would exaggerate the radio speed of a compressed transfer.

Changing the starting state changed the result. A single generic XZ code run into blank flash took 9.977 s. The single generic lookup-table run over existing code took 6.894 s. Pre-erasing a slot outside the timed interval can remove a meaningful part of the work. The blank figures include no time for preparing the blank state.

The [second end-to-end sequence](../bench/results/continuous.csv) alternated A and B sixteen times with no retry before BEGIN. Both final images and sequence records were checked by USB. For 1,894 KiB updates with roughly 3.1 kB delta data the median direct-link measurements were 2.087 s to READY, 4.142 s to VALID, and 5.609 s from client launch to VALID (two samples). RV01 took 2.029, 4.077 and 6.733 s respectively (three samples). For this small change the extra link setup outweighed the transfer saving.

The macOS arm64 CLI was extracted from the hardware test archive and tested once more on the physical board. Later packaging checks added offline delta inspection and native backend diagnostics. They did not change the wire protocol. The embedded release app (371,424 bytes, 208,316 over XZ01) reached READY in 2.905 s using RV01. A separate run from the cross-platform Python sender on macOS used an ordinary BLE connection and transferred the minimal image (347,424 bytes, 194,028 over XZ01) in 4.303 s. Both booted into B, reported VALID and matched USB verification. Different payloads and links make these compatibility checks unsuitable for ranking the clients.

### Receiver size

| Profile | Application image | FastOTA archive contribution to ELF | Per-slot limit |
|---|---:|---:|---:|
| Embedded | 371,424 B | 20,428 B | 2,031,616 B |
| Minimal | 347,424 B | 11,063 B | 2,031,616 B |
| Dedicated FBL | 370,496 B | 20,358 B | 393,216 B TEST partition |
| Application for dedicated FBL | 122,032 B | component absent | 1,835,008 B |

The archive column is the `libfastota.a` contribution reported by `python -m esp_idf_size --archives` on the ELF map. It includes linked code and data. The full binary also includes the controller, NimBLE, IDF and application. The archive column excludes dependencies and dynamic heap. It cannot be used as the required space for a standalone loader. Exact build sizes can change with the compiler and IDF configuration.

The [tuning experiments](../bench/results/experiments.csv) include 8 and 16 KiB decoder output sizes and grouped RAW erases on both flash settings. We retained 8 KiB to leave more RAM free. The minimum observed XMC-D heap during the three code runs increased from about 29.6 kB to 44.5 kB with a 128 KiB receive FIFO. The generic grouped-erase experiment slowed RAW to 26.106 s median, so standard RAW still uses small sectors. On qualified XMC-D the release RAW erase calls totaled about 3.3 s per run, down from roughly 14 s. The radio overlapped this work, limiting the overall gain.

## Reference series with a 1,894 KiB workload

Each target is exactly **1,939,456 bytes**. Each row below uses three runs per profile. The generic build used ATT MTU 247 and up to 243 useful bytes per FT01 packet. The optional XMC-D build used MTU 498 and up to 494 bytes over two link-layer PDUs, with flash auto-suspend enabled. Both used an 8 KiB XZ output buffer. The benchmarks vary two tuning options together and do not isolate the individual effect of either option.

| Target and starting condition | Encoding | Generic wire bytes | Generic median | XMC-D wire bytes | XMC-D median |
|---|---|---:|---:|---:|---:|
| High-entropy image over lookup | RAW | 1,939,456 | 24.762 s | 1,939,456 | 24.146 s |
| Code mix over high-entropy image | XZ01 | 774,368 | 12.063 s | 774,368 | **10.222 s** |
| High-repetition tables into blank slot | XZ01 | 296,924 | **4.858 s** | 296,924 | 5.024 s |
| Delta over related code already in destination | DP02 | 41,135 | **2.111 s** | 41,981 | 2.206 s |
| Same delta into blank destination | DP02 | 41,135 | **3.667 s** | 41,981 | 3.711 s |

See all [generic](../bench/results/generic.csv) and [XMC-D](../bench/results/xmc-d.csv) trials, including extra one-off controls. The XMC-D code runs took 9.899, 10.518 and 10.222 s. In the fastest of those three the board received 774,368 bytes over 9.064 s, about 85.43 kB/s. Final verification and selection took about 0.744 s. On the generic profile all three blank-slot table runs finished within five seconds. With code already in the destination that same table update took 6.834 s in a separate single trial. The old contents matter even for a self-contained full image.

The synthetic code mix adds unique RISC-V executable sections from the local IDF and toolchain archives to a bootable demo's resource segment. It is a reproducible type of workload, not a measurement of a particular production app. The lookup image contains RGB565-to-grayscale tables with several coefficient sets. The entropy test uses seeded pseudorandom data. All images have a valid segment map, checksum and appended digest, and boot the demo. All bytes are covered by the integrity checks. The update case changes selected bytes. The base used for a delta is the running app. The `inactive_before` column describes the *other* slot, which determines how much programming can be skipped.

**Full slot.** 1,894 KiB leaves 90 KiB free in this layout. [Twelve additional trials](../bench/results/slot-limit.csv) used exactly **2,031,616 bytes** (1,984 KiB). XZ01 code took 10.459 and 10.868 s. Matching-destination DP02 took 2.253 and 2.295 s. All twelve reached VALID and matched USB verification. The dedicated layout has smaller slots and is excluded.

## Which stage limits the result?

| Measurement | Result on this setup |
|---|---:|
| [Six 1,894 KiB RAM-only GATT runs](../bench/results/radio.csv) | 73.147–82.832 kB/s, median 80.614 kB/s |
| Best short GATT / L2CAP CoC samples | 88.488 / 86.620 kB/s |
| Generic programming calls in RAW trials | about 0.84 MB/s |
| Generic sector erases in RAW trials | about 0.207 MB/s |
| Generic mixed erases with 64 KiB groups in code XZ trials | about 0.69 MB/s |

The radio file contains 150 RAM-only samples from six sweeps, including nine CoC samples. `client_write_bytes` is the requested host write size. `ce_min_units` and `ce_max_units` are the requested connection-event lengths in 0.625 ms units. `dle_setting` identifies a tuning preset within each sweep. `rx_octets` is negotiated. Short-run peaks and separate long runs can differ with scheduling. Finite callback windows are especially optimistic for tiny patches. CoC showed no consistent reason to replace GATT here.

Program and erase rates divide total affected bytes by measured SDK call time. Erasing and writing are serialized on one flash chip. Individual timings can include scheduler and suspension time. Cache-off intervals can stall radio work. Flash suspend can increase the duration of a flash call while reducing the overall update time. The radio controller, queued input, decoder and flash writer overlap in time. Adding their elapsed times would double count. These figures depend on the flash model and its previous contents. They are not rated chip maxima.

## What would 12 s raw or 5 s compressed require?

For an unencrypted 2M link, a 251-byte LL payload plus framing takes about 1,048 µs. The empty return packet takes 44 µs and the two interframe spaces add 300 µs. An ideal exchange takes 1,392 µs. After the L2CAP and ATT headers there are 244 value bytes, or 243 FT01 bytes. A continuously busy link would give about **174.6 kB/s** of FT01 data. With two full PDUs per 494-byte write this becomes **177.4 kB/s**. At six full exchanges per 8.75 ms event the corresponding scheduling estimates are 166.6 and 169.4 kB/s. They ignore retries, host limits, reverse traffic, setup and flash verification. See [the packet timing calculation](https://novelbits.io/bluetooth-5-speed-maximum-throughput/) and [Espressif's NimBLE throughput example](https://github.com/espressif/esp-idf/blob/master/examples/bluetooth/nimble/throughput_app/README.md), which reports roughly 1.34 Mbit/s on C3 with 2M PHY in its own reference setup.

Raw 1,894 KiB in twelve seconds requires 161.6 kB/s before any tail costs. Reserving just 0.744 s for final verification raises it to 172.3 kB/s. A 774,368-byte code stream in five seconds needs 154.9 kB/s or 182.0 kB/s with the same reserve. Our Mac-to-C3 link did not sustain those rates. At 85 kB/s the five-second budget leaves about 362 kB for the compressed stream before other costs. Workload compressibility, a faster peer, or a matching base image changes the outcome.

The [Groundrun 20× report](https://groundrun.io/blog/faster-bluetooth-over-the-air-update-esp32/) compares different senders, including unconfirmed writes at 75 KB/s on its setup. Its baseline, devices, image and timing boundary differ. That ratio cannot be applied to the above numbers. See also the [esp-ota-ble project](https://github.com/fl4p/esp-ota-ble).

## Restart, interruption and recovery

[Sixteen consecutive updates](../bench/results/alternating.csv) alternated physical A and B slots, including RAW, ZL01, XZ01, DP01 and DP02. Each boot reported VALID. At the end both images and the boot-selection records were checked over USB. For the 1,894 KiB small DP02 samples the direct link had median 2.090 s to READY, 4.143 s to VALID and 5.706 s from process launch to VALID (two trials). RV01 had medians of 2.035, 4.084 and 6.547 s respectively (three trials). The extra rendezvous is often unnecessary for a small patch. A preceding development series identified stale host connections immediately after reboot. The Apple sender retries only before BEGIN, with the same device identity.

Separate hardware tests exercised the wrong product, a duplicate packet, a mismatched base, corrupt XZ, incorrect final digest, cancellation, disconnection, 30 s idle expiry and a forced reset during transfer. XZ was also cancelled after 60% acknowledgement and after the final data ACK before FINISH. The original boot selection remained intact. A deliberately failed health test made the trial slot INVALID. Reset before trial confirmation made it ABORTED. The previous valid image booted in both cases. These were wired reset and protocol tests. Random supply brownouts and independent hardware revisions remain outside the test.

The embedded software maintenance request was exercised across a reset. The TEST-partition loader was reached by making both lab application headers invalid while preserving the existing bootloader. An unapproved session wrote no data. Cross-layout firmware was rejected. A restricted fixture then transferred the standalone application in both directions, with both VALID boots and USB readback.

In the [release-layout run](../bench/results/dedicated.csv), an XZ01 table image of 1,835,008 bytes filled B exactly through the last byte before the loader at 0x390000. The 156,392-byte transfer took 4.966 s to READY. After checking both the application and the adjacent TEST image, the lab deliberately invalidated the target header to exercise fallback. The unmodified 122,032-byte application went to A in 1.098 s using a 63,708-byte stream. Both images booted and became VALID. The shipping 370,496-byte loader was used for the no-approval check. The restricted two-image test build was 370,624 bytes. This verifies slot boundaries with the original bootloader preserved. The transfer order is a recovery experiment. Normal installations should keep the previous valid slot intact.

The release bootloader's physical GPIO3 entry gesture and manual approvals need separate verification on the intended board.

## Reproduce

```sh
python3 bench/report.py
python3 tools/build_firmware.py embedded
python3 bench/corpus.py --build build/embedded --out build/workloads

# Separate 1,792 KiB application for the dedicated layout
python3 tools/build_firmware.py application
python3 bench/standalone.py build/application/fastota_app.bin build/workloads/standalone.bin
```

Use a fresh development board with backups and working USB rescue. Follow the [installation guide](installation.md). Build the target sidecars with [compress.py](../tools/compress.py) and [pack.py](../tools/pack.py). Select the exact old binary for a delta. Record negotiated PHY, DLE, MTU, slot history and time to READY. Verify the new slot after boot. Do not clear an old production slot to improve a benchmark. Keep trial counts, failure cases and retries. Toolchain changes alter generated images, wire lengths and times. The public generator supplies the workload types, not copies of the lab receiver or its local approvals.
