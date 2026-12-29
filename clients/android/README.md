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

## Connect while choosing firmware · 连接时预热

Leave **Prepare faster BLE when connecting (RB01)** checked, select the device and then choose your file. The app can advertise its temporary handoff service and establish the return link while the file picker is open. Start never waits for a channel survey. If you tap it immediately, the connection may still need to finish. Disconnect to change the initial choice. Turning off acceleration or declining advertising permission keeps the direct path available. A switch with an uncertain outcome is never repeated.

With [RF01](../../docs/protocol.md#rf01-preflight-for-android), the receiver checks the current phone map before connecting back. Android learns only from completed large updates. Per-board speed statistics stay in app-private preferences and expire after seven days. No test image is sent. The app never issues BEGIN or erases the spare slot while selecting files.

勾选「连接时预热蓝牙加速」，先连接设备，再选固件。预热期间不发固件、不擦备用区，仍须点击开始并在板上确认。立即点击时仍需完成剩余建链。要用直连，连接前取消勾选。RF01 由 C3 在反连前读取手机的信道表。安卓只保留本地设备代号、统计起始时间和大整包升级成功后的速度，七天后忽略旧记录。传输中不轮换试验信道。

## BF01 and BF02

On a compatible C3, keep link preparation enabled and choose an XZ01 full image. The phone and board can negotiate the first two connection intervals while you select the file. For a compressed payload of at least 512 KiB they combine the two header writes and allow the finish request to follow the last packet immediately. Keep the phone connected until READY. The board still requires confirmation and verifies the reconstructed image before selecting it. A board without BF01 uses the previous handshake. See the [wire format](../../docs/protocol.md#bf01-for-large-xz01-images).

配套的 C3 接收端支持 BF01 时，保持蓝牙预热开启，连接设备后再选文件。前两档连接间隔可以在选包时协商。XZ01 整包压缩后达到 512 KiB 时，安卓会合并两次包头写入，在最后一个数据包发出后排队提交。板端仍需确认，解压、写入和校验全部通过才会选中备用区。请等到 READY 再断开。旧设备自动保留原握手。手机会综合同一设备过去几次成功更新的速度，减少一次干扰对下次选信道的影响。

RC5 also combines the header for XZ01 payloads from 128 KiB to just under 512 KiB when both connections advertise [BF02](../../docs/protocol.md#bf02-for-medium-xz01-images) and BF01. Keep link preparation enabled. An older board uses two writes for this size range. A valid sidecar prepared with `tools/compress.py --best` can be selected alongside the original application.

RC5 将合并握手扩展到压缩后 128 KiB 至不足 512 KiB 的整包。保持预热开启，安卓在两次连接都发现 BF01 和 BF02 时自动启用。旧板仍可升级。离线用 `tools/compress.py --best` 制包时，把生成的 `.fxz` 和原应用 `.bin` 一起选入。

The [optional TX18 build](../../docs/installation.md#bf01-tx18) changes the C3 return link only. Use it on a qualified setup. The same APK supports both power profiles.

同一个 APK 兼容默认功率版和 [TX18 实验版](../../docs/installation.zh-CN.md#bf01-tx18)。后者仅在支持 BF01 的反向连接上请求 +18 dBm。使用前核实供电、天线和当地射频限制。

## RB01

The [XMC-D preview](../../docs/installation.md#xmc-d-preview) adds an optional faster BLE link. Choose an XZ01 full image on a compatible 2M-capable phone and board. Keep **Prepare faster BLE when connecting (RB01)** enabled before selecting a board. If Android asks for nearby-device advertising, allow it for a temporary random BLE service. If advertising is unavailable before the switch, the original link carries the update. An initial connection failure with Android status 62 gets up to two retries on the selected device, after 250 and 500 ms. This is limited to the first connection before discovery. If the switch itself fails, reconnect and uncheck RB01 for a direct retry. No unconfirmed write is replayed. Physical approval remains mandatory.

安卓加速版和 [XMC-D 预发布固件](../../docs/installation.zh-CN.md#xmc-d-加速预发布版)配套使用。使用支持 2M 的手机时，选板前勾选「连接时预热蓝牙加速（RB01）」。手机会短时广播一个随机服务，等待选中的板子回连。广播不可用时仍可直连。安卓在首次建立连接时返回状态 62，客户端会在 250 ms、500 ms 后对同一设备最多重试两次。仅限首次服务发现之前。发出切换指令后如回连失败，重新连接并取消勾选 RB01 即可直连重试。回连后重新核对项目名、分区、容量和基线摘要，板端仍需按键确认。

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
