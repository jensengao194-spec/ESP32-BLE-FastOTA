# How fast is FastOTA?

[Results as CSV](../bench/results) · [Recalculate the results](../bench/report.py) · [Installation](installation.md)

These are engineering measurements on one board. Results depend on the image, the phone, the flash and radio conditions. Run `python3 bench/report.py` to recalculate the Android numbers from the CSV files. The [current poster](#reading-the-super-mini-poster) combines RC5 Android results with earlier Mac measurements. The [RC4 ten-run series](#android-bf01-full-image-tests) is preserved below.

## Android RC5 benchmarks

The [46 runs](../bench/results/ble-android-rc5.csv) include tuning, fallback and alternative encoders. Each row records a complete transfer. The two final sets below use prebuilt XZ01 files, grouped application checksums and an overlapping first erase. They use all five runs per size in the `overlap` group, including the follow-up trials.

| Image | Application → wire (B) | Mean BEGIN → READY | Fastest | BLE data | Effective application |
|---|---:|---:|---:|---:|---:|
| Real application · BF02 | 676,752 → 344,788 | 3.5156 s | 3.500 s | 102.19 kB/s | 192.50 kB/s |
| Application with four PNGs · BF01 | 1,987,472 → 1,550,184 | 10.7126 s | 10.588 s | 148.17 kB/s | 185.53 kB/s |

BLE data uses compressed bytes from RECEIVE to the final cumulative ACK. Effective throughput uses application bytes from BEGIN to READY. Both rates divide total bytes by total elapsed time. The fastest single run on the larger image reached 149.88 kB/s during data transfer and 187.71 kB/s effective. Mean Start → READY was 3.5296 and 10.7252 s. Including connection and the file-selection simulation, the means were 8.1192 and 15.2536 s.

The Android test Activity and instrumented ESP32-C3 Super Mini shared the production transfer code. The phone and 4 MiB XMC-D board stayed in place. The final groups used TX18, RF01 profile 1, 2M in both directions, DLE 251 and MTU 498. The board started its first scheduled 64 KiB erase 45–49 ms before DATA, after local approval and the installation guard. Each run started with 0xA5 in the spare slot. The bench allowed only the two expected image hashes. It checked the active slot, target image and both OTA records over USB and logged both guard decisions. Automatic reboot was off. The public demo requires local confirmation. These times exclude offline compression, connection setup, human approval, first boot and rollback.

The two earlier small-image baseline runs averaged 3.7765 s. With the updated decoder and grouped checksum the mean was 3.6785 s, then 3.5858 s with BF02. On the large image, BF01 remained in use and the five pre-overlap runs averaged 10.9330 s. Radio conditions varied between groups. Only the observed 45–49 ms lead measures the overlap directly.

The offline BT3 search saved 300 and 1,024 wire bytes with the same 80 KiB FIFO. The four trials did not show a repeatable time saving. A lab-only RISC-V BCJ filter with a 64 KiB dictionary cut the FIFO to 48 KiB. Its large-image times were 11.893 and 12.158 s, with the second on profile 0. The receiver keeps the original LZMA2-only format. The separate copy-loop experiment also stayed out of the build. Missing counters in the CSV indicate uninstrumented builds.

最终两组各 5 次。真实固件平均 **3.516 秒**，含四张 PNG 的整包平均 **10.713 秒**，大包 5 次全部低于 11 秒。测速从 BEGIN 到 READY，台架使用预先核对的镜像摘要自动确认，未计入建链、预压缩、人工按键和重启。46 次均通过 USB 回读及启动记录检查，新应用首次启动和回滚未在本轮测试。两种更高压缩比方案都没表现出稳定的总时长优势。BT3 仅作为离线制包候选，BCJ 未启用。

## Android BF01 full-image tests

In RC4, **180.92 kB/s average effective speed** comes from 10 × 1,987,472 application bytes over 109,854 ms. The quickest run took 10,856 ms, or **183.08 kB/s**. Neither number describes the BLE payload rate.

The first five warm transfers averaged **10.9884 s** from BEGIN to READY. We then cleared only the test app's channel history, started once immediately, and let Android learn from that transfer. The next five warm transfers used the same settings and averaged **10.9824 s**. [All 25 fixed-profile runs](../bench/results/ble-android-bf01.csv) include three earlier development cohorts. The first-use test and tuning trials are separate.

| TX18, 37.5 ms | Individual BEGIN → READY times (s) | Mean (s) | Mean Start → READY (s) |
|---|---|---:|---:|
| First five | 10.889 / 10.968 / 10.939 / 11.109 / 11.037 | 10.9884 | 11.0022 |
| After one fresh update | 10.976 / 11.036 / 11.022 / 10.856 / 11.022 | 10.9824 | 10.9962 |
| All ten | 10.856–11.109 | 10.9854 | 10.9992 |

Across both sets, 5 of 10 finished in under 11 s. The aggregate rate from RECEIVE to the final full credit was 144.88 kB/s, with a best single-run data-phase average of 146.645 kB/s. From BEGIN to READY, the compressed and reconstructed rates were 141.11 and 180.92 kB/s. Rates use total bytes divided by total time, with 1 kB = 1,000 bytes.

The same 1,987,472-byte application with four PNGs produced a 1,550,184-byte XZ01 payload. The Android 16 test phone (vivo V2301A) and ESP32-C3 with 4 MiB XMC-D stayed in place. The controller reported the +18 dBm setting on the return connection. Radiated power was not measured. The ten runs used MTU 498, 251-byte RX data length, 2M PHY both ways and a learned RF01 profile avoiding channels 12–28. Each run used an already compressed file. The Android test Activity simulated about 3.2 s of file selection after the initial connection snapshot, giving a mean of 15.3454 s from connection to READY. The normal app adds no timer. With empty history, the separate immediate start took 12.831 s from Start to READY, including link preparation.

Each inactive slot started filled with 0xA5. The controlled receiver checked the exact digest against a test allowlist for approval. All ten complete images and OTA selection records were checked over USB. After a separate forced disconnect at 558,220 acknowledged bytes, the running slot remained valid and unchanged, and the incomplete slot stayed unselected. Automatic reboot was disabled on the bench. The public demo requires local confirmation. Manual confirmation time, first boot and validation under load are outside these timings.

同一份 1,987,472 字节整包压成 1,550,184 字节，手机和板子保持原位。两组各 5 次，合计 BEGIN 到 READY 平均 **10.9854 秒**，点击开始到 READY 平均 **10.9992 秒**，共 5 次低于 11 秒。没有历史记录且立即开始时，点击到 READY 为 12.831 秒。台架按预先核对的镜像摘要确认，10 次均回读完整镜像并核对启动记录。结果不包含人工按键等待、首次启动或带载运行。

## Reading the Super Mini poster

The [bilingual poster](images/fastota-esp32-c3-super-mini.png) uses the ten final Android runs in the [RC5 dataset](../bench/results/ble-android-rc5.csv) and the [earlier Mac runs](../bench/results/ble-full-android-macos.csv). Both senders used the same images and XZ01 files. The Mac tests predate TX18.

| Image and sender | Original → XZ01 (bytes) | Sample | BEGIN → READY | BLE data (kB/s) | Effective app (kB/s) |
|---|---|---|---:|---:|---:|
| Real app · Android | 676,752 → 344,788 | Mean of 5 warm runs | 3.516 s | 102.19 | 192.50 |
| Real app · macOS | 676,752 → 344,788 | 1 earlier run | 3.735 s | 97.84 | 181.19 |
| Test app · Android | 1,987,472 → 1,550,184 | Mean of 5 warm runs | 10.713 s | 148.17 | 185.53 |
| Test app · macOS | 1,987,472 → 1,550,184 | Median of 3 earlier runs | 16.494 s | 96.97 | 120.50 |

BLE data uses compressed bytes over the data phase. Effective throughput uses the original size over BEGIN to READY. Android rates use total bytes divided by total time for each size. For Mac, the test image uses the median of each column. The RC4 first-use result of 12.831 s from tapping Start appears only in the historical series.

海报中的安卓成绩取 RC5 最终两组，真实应用和测试固件各 5 次。1.99 MB 整包平均有效速度 **185.53 kB/s**，最快一轮 **187.71 kB/s**，压缩数据在蓝牙上传输的均速为 **148.17 kB/s**。Mac 成绩为早期同镜像实测，真实应用 1 次，测试固件取 3 次的中位数。

## Android preflight with RF01

For a 1,987,472-byte app with four PNGs, the median from pressing Start to READY was **11.120 s**. The C3 used 1,550,184 bytes of prepared XZ01 data. The five warm runs simulated a 3.2 s pause for file selection after the initial snapshot. The reverse link was ready before Start in all five. [Seven individual measurements](../bench/results/ble-android-preflight.csv) include two immediate starts.

| Android run | Start → BEGIN | BEGIN → READY | Start → READY | First connect → READY | Transfer kB/s |
|---|---:|---:|---:|---:|---:|
| First use, immediate | 1.396 s | 11.565 s | 12.961 s | 14.030 s | 137.82 |
| Warm, median of five | 0.013 s | 11.100 s | 11.120 s | 15.431 s | 143.96 |
| Learned profile, immediate | 0.924 s | 11.053 s | 11.976 s | 13.081 s | 144.77 |

The warm Start → BEGIN samples were 13, 10, 13, 14 and 20 ms. The first-connect column includes the selection pause. Immediate starts still pay for unfinished connection work. Columns use independent medians. Button times come from Android event logs, which differ from the internal timers by up to 2 ms. Transfer rate is XZ01 bytes divided by RECEIVE → FINISH in decimal kB/s. Warm effective throughput over BEGIN → READY was 139.66 kB/s.

The test used one vivo V2301A, Android 16, and one ESP32-C3 with 4 MiB XMC-D flash. A test Activity used the Android transfer engine and a controlled receiver accepted only preselected images. The app used the full map first. After that transfer it tried the middle-band exclusion and kept it. The bench recorded the map before every BEGIN. There were no data-phase host map changes. No extra packets were sent to measure speed. Each inactive slot was filled with 0xA5. All seven transfers matched over USB, including the new boot record. Reboot into the new image was disabled. On a separate forced disconnect after 545,870 acknowledged bytes, the original slot stayed selected and unchanged.

安卓在选中设备后预热反向连接。5 次模拟选包测试从点击开始到 BEGIN 的中位数为 **13 毫秒**，从点击到 READY 为 **11.120 秒**。从首次连接计算为 15.431 秒，包含约 3.2 秒的模拟选包时间。首次使用并立即点击时，从点击到 READY 为 12.961 秒，已有速度记录后立即点击的一次为 11.976 秒。以上均为单机台架实测，未计入新镜像首次启动。

## Android bulk profile on ESP32-C3

For a 1,987,472-byte image with four PNGs, the median was **11.317 s** from BEGIN to READY. The fastest run took **11.149 s**. All five runs used the same 1,550,184-byte XZ01 payload as the earlier comparison below. The median from first connection to READY was **13.559 s**. [See the individual runs](../bench/results/ble-android-bulk.csv).

| Image | Runs | BEGIN → READY | Transfer (kB/s) | Effective (kB/s) | Connect → READY |
|---|---:|---:|---:|---:|---:|
| App, 676,752 → 344,788 B | 1 | 3.571 s | 101.29 | 96.55 | 5.541 s |
| App + 4 PNGs | 5 | 11.317 s | 140.67 | 136.98 | 13.559 s |

These are medians per column. The highest single-run transfer average was **143.18 kB/s**. Transfer uses XZ01 bytes over RECEIVE → FINISH. Effective uses the same bytes over BEGIN → READY. The C3 used its original controller event scheduling and an optimized image verification path. Median FINISH → READY fell from 494 to 277 ms. After adding bounded initial connection retries, one separate large transfer took 11.363 s.

A vivo V2301A running Android 16 sent prepared full images over BLE 2M to an ESP32-C3 with 4 MiB XMC-D flash. Both ends used test harnesses around the FastOTA transport. The receiver accepted only approved hashes, with automatic reboot disabled. Each run started with the inactive slot filled with 0xA5. The bench checked the new slot contents and boot record over USB. Times exclude scanning, compression, manual approval and boot. A trial boot and rollback were outside this test.

同一台安卓手机发送相同的压缩整包，5 次从 BEGIN 到 READY 的中位数为 **11.317 秒**，最快 **11.149 秒**。算上首次连接，中位数为 **13.559 秒**。每轮都先填满备用区，再经纯蓝牙完成解压、擦写、校验和选区。USB 回读确认镜像和启动记录一致。台架按预设摘要批准镜像，在重启前结束计时，未验证新固件首次启动。

## Android and macOS full updates

**Earlier Android and Mac baseline.** These [ten runs](../bench/results/ble-full-android-macos.csv) used the original bench receiver. The [RC1 preview](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.1) kept physical approval. The historical table below uses compressed bytes in both speed columns. The [current poster](#reading-the-super-mini-poster) uses the size of the original application for effective speed.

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

**以下是较早版本的对照数据。** [新版海报及计算方法](#reading-the-super-mini-poster)列在上方。同一块 ESP32-C3 使用 XMC-D Flash 和优化版台架接收程序。[RB01 预发布版](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.1)移植了这些优化，保留实体按键确认。下列数据来自原台架程序。海报采用 ESP32-C3 Super Mini 示意渲染。安卓和 Mac 对两种固件分别发送相同的 XZ01 整包，全程只用蓝牙，不使用差分。

- **真实固件**从 676,752 字节压缩到 344,788 字节。各测 1 次，安卓 **3.811 秒**，Mac **3.735 秒**。
- **测试固件**在同一应用中加入 4 张 PNG，从 1,987,472 字节压缩到 1,550,184 字节。安卓 5 次为 11.956、11.758、11.702、11.714 和 11.749 秒，中位数 **11.749 秒**。Mac 3 次的中位数为 **16.494 秒**。
- **速度口径**按压缩字节数计算，1 kB 为 1,000 字节。传输速度计 RECEIVE 到 FINISH，有效速度计 BEGIN 到 READY。多次测试按列取中位数。这组早期安卓测试的最快单轮传输均速为 **139.03 kB/s**。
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

For the 1,550,184-byte BF01 payload, run `python3 bench/airtime.py 1550184 --interval-us 37500`.
There are 3,138 full writes and one 12-byte tail. With no MIC and only empty responses,
6,276 full and one partial LL payload take **8.736660 s** of ideal continuous exchange cycles.
At a fixed 37.5 ms, 26 full exchanges per event would yield **171.25 kB/s**, about **9.052 s**
at steady state. The link actually changes intervals. This model excludes event scheduling
losses, acknowledgements carrying Status, interference, retries, transfer setup, drain and
final selection. Compare it with the measured **compressed** data leg. The reconstructed
firmware rate and the 2 Mbit/s PHY rate describe different quantities.
See the [Bluetooth Core Link Layer](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-54/out/en/low-energy-controller/link-layer-specification.html)
for packet framing and inter-frame spacing.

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
