# FastOTA for Android

Native Java client for [FastOTA v1](../../docs/protocol.md) on ESP32-C3. Android 8.0 or newer, English and Simplified Chinese. No application libraries, Internet permission, pairing step or storage permission are required. The system document picker gives the app read access to the selected files.

## Build and test

Use JDK 17, Gradle 9.3.1, Android SDK platform 36 and Build Tools 35.0.0 and 36.0.0. Set `ANDROID_HOME` to the SDK and put JDK 17 and Gradle on your path. The build pins Android Gradle Plugin 8.13.1. The first build requires Google Maven and Maven Central. Run from this directory.

```sh
./test.sh
gradle :app:assembleDebug :app:lintDebug
adb -s EMULATOR_OR_PHONE_SERIAL install -r app/build/outputs/apk/debug/app-debug.apk
```

The test script only needs a JDK and a POSIX shell. It uses synthetic data and leaves no class files in the source tree. It checks ESP image parsing, SHA-256 and checksum failures, exact product and capacity checks, compression, DP and XZ sidecar integrity, XZ flags/filter/dictionary/index/CRC32 checks, selection policies, both headers, window limits, delayed or impossible ACKs, sequence rollover, legacy offsets and READY gating. A debug APK is signed with the developer machine's Android debug key. For a release, use your own signing configuration outside this checkout.

## Update

1. Put the board in its dedicated FastOTA mode. Tap **Scan**, grant Nearby Devices on Android 12+, or grant location and enable Location on Android 8–11. Pick the intended service advertiser by name and address. Scan results remain selectable after the 15-second scan.
2. Choose the complete, unsigned ESP-IDF application `.bin` with its embedded hash. Optionally add one release sidecar: DP01, DP02 or a prepared XZ01 `.fxz`. The phone never compresses XZ. Each file is limited to 8 MiB for memory use. The board reports the actual slot limit. Selecting another application clears the old sidecar.
3. Choose **Automatic**, **Full image only**, or **Delta only**. Automatic prefers a smaller supported DP01 / DP02 sidecar that matches the target and running-image identity, then picks the shortest negotiated full encoding among XZ01, zlib and raw. Full image only compares those full encodings. Delta only requires a valid smaller DP01 / DP02 sidecar and rejects `.fxz`. Invalid sidecars are reported before BEGIN; automatic and full-image modes use the shortest supported full fallback. The client checks the XZ01 sidecar hashes, wire length, XZ stream and footer, CRC32 flags and checksums, LZMA2-only filter, 2 MiB maximum dictionary, block/index bounds and target block CRCs. The board remains responsible for decoding the LZMA2 data and verifying final output. File extensions alone never select a format.
4. Tap **Start update**. Compare the first 16 hex digits with the board's prompt and press its button once if they match. Keep the app visible and the board powered. **Cancel update** is available until commit. Reconnect and start over after an error or disconnect. Check the board first if the result is uncertain.
5. Progress and average KiB/s use cumulative wire bytes confirmed by the board. At 100% wait for **READY**. This means the board reports that it verified and selected the image. Choose **Reboot now** or wait about eight seconds. Check the first-boot self-test and possible rollback on the device.

## Implementation and limits

- `Protocol.java` parses the complete image, builds the zlib candidate, validates bounded DP records and preflights XZ01 sidecars. Android does not decode or create XZ data. XZ compressed payload decoding and final target verification are performed by the board. The device exposes the running digest and slot capacity, but no running-image bytes or exact length. The firmware must enforce actual source bounds, reconstruct the image and verify readback. SHA-256 alone does not authenticate a publisher. Use trusted files.
- `BleSession.java` requests high priority and, where supported, 2M PHY. Actual settings depend on both devices. It waits for the notification subscription, reads Status and capabilities, then serializes Android GATT operations, including local write-without-response callbacks. Only RECEIVE opens the data window. Stalled notifications trigger Status reads. Uncertain writes are never replayed. Confirmation and preparation share a 150-second budget, and READY has a 30-second deadline after commit.
- `MainActivity.java` owns one foreground session. Files are processed off the UI thread and held in memory. Activity destruction closes GATT. There is no background update service or partial resume.
- For hardware acceptance, test both a matching and a mismatched product, cancel during confirmation, interrupt during data, verify each supported encoding, and confirm first boot independently. Emulator tests cannot establish radio throughput, flash integrity or rollback behavior.

## 中文使用说明

按上方命令构建和安装。开发板进入 FastOTA 模式后，点「搜索设备」并按名称和地址选中目标。Android 12 及以上需要附近设备权限，Android 8–11 还需要位置权限及系统定位开关。

选择带内嵌 SHA-256 的完整应用固件，可再选一个 DP01、DP02 或预先生成的 XZ01 `.fxz` 侧包；手机不会压缩 XZ。在「自动选择」「仅整包」「仅差分」中选择策略。自动模式优先使用匹配且更小的差分包，否则在已协商的 XZ01、zlib、原包中选最短整包；仅差分模式要求有效的 DP01 / DP02，拒绝 `.fxz`。侧包在发送 BEGIN 前校验，自动和仅整包模式会在侧包无效时回退到最短可用整包。

客户端检查 XZ01 的目标散列、传输散列、wire 大小、XZ 封装和 CRC32、LZMA2 过滤器、字典上限、块索引及目标数据对应的块 CRC32。压缩流解码和最终固件校验仍由开发板完成。只有收到校验完成的 READY，客户端才报告固件已选为启动分区。

点「开始升级」，核对设备与手机上的目标散列前 16 位，确认一致后按一次板上实体键。保持应用在前台。提交前可取消，中断后需检查设备并重新连接。进度由设备确认，100% 时仍需等待 READY。可立即复位或等待约 8 秒自动复位，首次启动自检和回滚结果需另行确认。
