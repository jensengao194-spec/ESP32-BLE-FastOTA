# FastOTA for Android

Native Java client for [FastOTA v1](../../docs/protocol.md) on ESP32-C3. Android 8.0 or newer, English and Simplified Chinese. Compression runs on the device. No Internet or storage permission is required. The system document picker gives the app read access to the selected files.

## Build and test

Use JDK 17, Gradle 9.3.1, Android SDK platform 36 and Build Tools 35.0.0 and 36.0.0. Set `ANDROID_HOME` to the SDK and put JDK 17 and Gradle on your path. The build pins Android Gradle Plugin 8.13.1. The first build requires Google Maven and Maven Central. Run from this directory.

```sh
./test.sh
gradle :app:checkCompression :app:assembleDebug :app:lintDebug
adb -s EMULATOR_OR_PHONE_SERIAL install -r app/build/outputs/apk/debug/app-debug.apk
```

The test script only needs a JDK and a POSIX shell. It uses synthetic data and leaves no class files in the source tree. It checks ESP image parsing, SHA-256 and checksum failures, exact product and capacity checks, compression, DP and XZ sidecar integrity, XZ flags/filter/dictionary/index/CRC32 checks, selection policies, both headers, window limits, delayed or impossible ACKs, sequence rollover, legacy offsets and READY gating. A debug APK is signed with the developer machine's Android debug key. For a release, use your own signing configuration outside this checkout.

## Update

1. Put the board in its dedicated FastOTA mode. Tap **Scan**, grant Nearby Devices on Android 12+, or grant location and enable Location on Android 8–11. Pick the intended service advertiser by name and address. Scan results remain selectable after the 15-second scan.
2. Choose the complete ESP-IDF application `.bin` with its embedded hash. A DP01, DP02 or XZ01 sidecar is optional.
3. Keep **Auto compress** to prepare XZ01 and zlib in the file worker and choose a smaller supported encoding. Small matching patches skip XZ encoding. Larger patches compete with the full candidates. Low-memory devices can use zlib or RAW. **Full image only** ignores patches. **Delta only** stops if the patch is unusable.
4. Tap **Start update**. Compare the first 16 hex digits with the board's prompt and press its button once if they match. Keep the app visible and the board powered. **Cancel update** is available until commit. Reconnect and start over after an error or disconnect. Check the board first if the result is uncertain.
5. Progress and average KiB/s use cumulative wire bytes confirmed by the board. At 100% wait for **READY**. This means the board reports that it verified and selected the image. Choose **Reboot now** or wait about eight seconds. Check the first-boot self-test and possible rollback on the device.

## RB01

The [XMC-D preview](../../docs/installation.md#xmc-d-preview) adds an optional faster BLE link. Choose an XZ01 full image on a compatible 2M-capable phone and board. Leave **Try a faster BLE link (RB01)** checked. If Android asks for nearby-device advertising, allow it for a temporary random BLE service. If advertising is unavailable before the switch, the original link carries the update. If the switch itself fails, reconnect and uncheck RB01 for a direct retry. No unconfirmed write is replayed. Physical approval remains mandatory.

安卓加速版和 [XMC-D 预发布固件](../../docs/installation.zh-CN.md#xmc-d-加速预发布版)配套使用。支持 2M 的手机连接 RB01 开发板并选中 XZ01 整包后，会显示「尝试蓝牙加速」。手机会短时广播一个随机服务，等待选中的板子回连。广播不可用时仍可直连。发出切换指令后如回连失败，重新连接并取消勾选 RB01 即可直连重试。回连后重新核对项目名、分区、容量和基线摘要，板端仍需按键确认。

## Implementation and limits

- `Protocol.java` checks image identity, zlib and patch records. `XzCompression.java` uses [XZ for Java 1.13](https://tukaani.org/xz/java.html) to produce a CRC32 stream with a 1 MiB dictionary for applications up to 2 MiB. With less than 24 MiB of heap headroom the sender skips new XZ encoding. Supplied XZ files must pass framing, index, CRC and dictionary checks. Before sending, the client compares decoded bytes with the selected app. The receiver independently reconstructs and verifies the inactive slot. SHA-256 alone cannot authenticate the publisher.
- `BleSession.java` requests high priority and, where supported, 2M PHY. Actual settings depend on both devices. It waits for the notification subscription, reads Status and capabilities, then serializes Android GATT operations, including local write-without-response callbacks. Only RECEIVE opens the data window. Stalled notifications trigger Status reads. Uncertain writes are never replayed. Confirmation and preparation share a 150-second budget, and READY has a 30-second deadline after commit.
- `MainActivity.java` owns one foreground session. Files are processed off the UI thread and held in memory. Activity destruction closes GATT. There is no background update service or partial resume.
- For hardware acceptance, test both a matching and a mismatched product, cancel during confirmation, interrupt during data, verify each supported encoding, and confirm first boot independently. Emulator tests cannot establish radio throughput, flash integrity or rollback behavior.

## 中文使用说明

按上方命令构建和安装。开发板进入 FastOTA 模式后，点「搜索设备」并按名称和地址选中目标。Android 12 及以上需要附近设备权限，Android 8–11 还需要位置权限及系统定位开关。

选择带内嵌 SHA-256 的完整应用 `.bin`，保留「自动压缩」。手机在文件线程生成支持的 XZ01 或 zlib 编码，无需手工制包。内存不足时保留 zlib 或原包。可额外选择一个 DP01、DP02 或 XZ01 文件。「仅整包」忽略差分，「仅差分」要求有效的小补丁。

客户端检查 XZ01 的目标散列、传输散列、wire 大小、XZ 封装和 CRC32、LZMA2 过滤器、字典上限、块索引及目标数据对应的块 CRC32。手机会先解压并比对原文件，开发板还会独立解码、写入和回读校验。只有收到校验完成的 READY，客户端才报告固件已选为启动分区。

点「开始升级」，核对设备与手机上的目标散列前 16 位，确认一致后按一次板上实体键。保持应用在前台。提交前可取消，中断后需检查设备并重新连接。进度由设备确认，100% 时仍需等待 READY。可立即复位或等待约 8 秒自动复位，首次启动自检和回滚结果需另行确认。

### PE01

Compressed full updates automatically negotiate [PE01](../../docs/protocol.md#pe01-erase-planning) for applications of at least 64 KiB when the device supports it and the link allows a 134-byte control write. Approval starts preparation of the inactive slot. Keep the board powered until READY and verify the trial boot. Older boards and patch updates use the original header.
