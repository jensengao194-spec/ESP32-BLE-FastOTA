# FastOTA for Apple

SwiftUI on macOS 13+ and iOS 16+, plus a macOS command-line sender. Both use
the same CoreBluetooth engine. The interface follows the preferred system
language (Chinese or English). No external Swift packages are required.

## 快速使用

在 Mac 上运行下方构建命令，打开输出目录中的 FastOTA.app。点击“搜索”，按设备标识选择开发板。
只选完整的 ESP32-C3 应用 .bin 即可，默认自动压缩。可选 .dp/.dp2 差分和预生成的 .fxz。支持 RV01 时，可在反向建链期间预压缩，最后仍按重连后的能力决定实际格式。
反向连接需固件明确支持 RV01。点击“开始更新”，核对目标摘要前 16 位，按开发板实体键。
提交前可以取消。READY 表示写入、校验和启动分区选择完成。此时可请求立即重启，
否则设备在约 8 秒后重启。试启动、自检和最终确认需在设备端核实。连接中断后重新搜索，
不要从猜测的偏移继续。命令行的 --yes 只跳过本机输入，首次系统蓝牙授权和实体键仍然必需。

## Build on macOS

From this directory, with Swift 5.9+ and a macOS SDK installed, use an empty
external output directory. The script uses a temporary SwiftPM scratch path,
embeds Bluetooth usage strings in the CLI, packages the app and signs both.
The default ad hoc signature is for local use on the build architecture.

```sh
OUT="$(mktemp -d)"
./check.sh
./build-mac.sh "$OUT"
"$OUT/fastota" --help
open "$OUT/FastOTA.app"
```

Set CLI_ONLY=1 for the sender alone. For external macOS distribution, set
SIGN_IDENTITY to the distributor's Developer ID Application identity, use the
distributor's own bundle identifiers, verify the signature and notarize the
final package with the distributor's Apple credentials. Staple and verify the
app before release. The build script does not upload anything. Build on each
supported CPU architecture or prepare a universal distribution separately.

## CLI

```sh
"$OUT/fastota" --check --bin app.bin
"$OUT/fastota" --check --bin app.bin --delta app.dp2 --xz app.fxz
"$OUT/fastota" --scan --timeout 15
"$OUT/fastota" --device "$DEVICE_UUID" --bin app.bin --reboot
"$OUT/fastota" --device "$DEVICE_UUID" --bin app.bin --delta update.dp2 --xz app.fxz --mode auto --turbo --yes
```

Use the **CoreBluetooth peripheral UUID** printed by the scan on this Mac.
Discovery filters by the FastOTA service. The sender never picks the first
device automatically. Keep the app in the foreground and permit Bluetooth.
The scan timeout in seconds is separate from connection and transfer deadlines.
By default the CLI asks for YES. The --yes flag skips only that local prompt.
Compare the displayed SHA-256 prefix before pressing the physical button.

| Mode | Wire selection |
| --- | --- |
| auto | Shortest supported valid raw, ZL01, or XZ01 full encoding; a smaller compatible DP01/DP02 sidecar can win |
| raw | Complete application bytes |
| full | Shortest supported valid raw, ZL01, or XZ01 encoding; ignores difference sidecars |
| delta | Require a valid matching DP01 or DP02 release sidecar |

A single `.bin` is enough. Auto uses a validated small patch first (up to
one eighth of the target unless a smaller XZ sidecar was supplied). Otherwise
it compares supported candidates. Use delta to forbid full-image fallback.
With RV01 the sender can prepare the .bin on a worker queue during handoff.
It still checks capabilities on the final connection before BEGIN.
`PREPARE total` measures encoding and plan selection. `wait` measures the part
after the final capability read. The offline preview assumes both codecs. `--xz` can be
combined with `--delta`; the client compares both against the other supported
full encodings and selects the smallest valid wire. `--check --bin app.bin --xz app.fxz`
validates the XZ01 sidecar against that exact application. With `--delta`, the
offline check also validates DP01 or DP02 wrapper digests, record structure,
bounds and output length, then prints the required base digest. Only a live
session can compare it with the active board. The offline check never sends
data and rejects incompatible transfer options.
XZ01 validation checks the 68-byte wrapper, both SHA-256 digests, original
length, single-stream framing, CRC32 flags/index, LZMA2-only filter and the
2 MiB dictionary limit. The sender uses [Apple Compression](https://developer.apple.com/documentation/compression/compression_lzma)
to encode a local XZ stream. It adapts only the native single-block output
for applications up to 2 MiB to [XZ with CRC32](https://tukaani.org/xz/xz-file-format.txt).
It decodes both generated and supplied candidates locally and checks exact
equality. Unsupported local formats fall back to ZL01 or RAW. The board also
validates the output and independently reads back flash. All selected wire data,
including forced full mode, must fit the reported slot capacity before BEGIN.
Only use trusted application images and sidecars. See the
[wire protocol](../../docs/protocol.md).

The optional --turbo flag requires an idle board advertising the RV01
capability on characteristic 0c. The Apple device temporarily advertises a
fresh private service, then sends 09 and its UUID in network order. It waits
for the old connection to close and the selected board to subscribe, retrieves
that same identifier and discovers the service again. A failed negotiation
times out after 15 seconds. Start a new session without --turbo for normal
mode. Some Apple devices may restrict simultaneous Bluetooth roles.

The requested window (1–64) is clamped to device credits and protocol limits.
The sender checks canSendWriteWithoutResponse for each packet. A stalled
notification stream triggers status reads. If the local queue stays blocked for
180 ms and all sent data has a cumulative ACK, the sender can use DATA
write-with-response one packet at a time when the characteristic supports it.
It checks status between response writes. It never retries a packet whose write
outcome is uncertain. The board has 150 seconds to reach RECEIVE, then a
20-second no-progress limit applies.
The sender waits up to 30 seconds for READY after commit.
Ctrl-C or SIGTERM requests cancellation before commit. After commit it waits
for the result. A failed session requires a fresh start.

Metrics use monotonic time. The wire rate is cumulative acknowledged payload
bytes per second divided by 1024, excluding prefixes. The last pre-commit line
measures the data phase. The READY line includes verification, and the target
rate uses original image bytes over RECEIVE→READY. BEGIN→READY also includes
physical confirmation. Backpressure counts observed OS stalls and their total
duration. Polls count extra status reads.

The CLI exits 0 at READY, or after the 05 write response when --reboot was
specified. A disconnect alone never proves readiness or first-boot success.
Exit codes 1, 2 and 130 indicate a session failure, invalid input and cancellation.
Scan and offline image checks also exit 0 on successful completion.

## Xcode and CI

Open FastOTA.xcodeproj in Xcode 15+ and choose the shared FastOTA scheme.
Set a unique bundle ID and signing team before running on a physical iPhone
or iPad. Keep the app active during a transfer. The simulator covers UI only.
The iOS target compiles the shared Swift sources directly and links system zlib.
The CLI and macOS app use SwiftPM. On a macOS CI host with full Xcode selected:

```sh
set -eu
WORK="$(mktemp -d)"
./check.sh
swift test --scratch-path "$WORK/swiftpm"
./build-mac.sh "$WORK/mac"
xcodebuild -project FastOTA.xcodeproj -scheme FastOTA -configuration Release \
  -destination 'generic/platform=iOS Simulator' -derivedDataPath "$WORK/sim" \
  CODE_SIGNING_ALLOWED=NO build
xcodebuild -project FastOTA.xcodeproj -scheme FastOTA -configuration Release \
  -destination 'generic/platform=iOS' -derivedDataPath "$WORK/device" \
  CODE_SIGNING_ALLOWED=NO build
```

The standalone check script runs the same protocol cases without XCTest on
Command Line Tools hosts. Neither tests nor app startup scan for devices.
For iOS distribution, use the team's signing configuration, archive the device
target in Xcode and validate the archive before export. Unsigned CI builds do
not establish installability, Bluetooth behavior, first boot or rollback.

## 连续升级与计时

设备刚重启时，系统可能还保留上一条连接。仅在发送 BEGIN 前，原始连接丢失时最多重连同一标识两次。反向切换和发送已经开始时不重放控制命令或数据。遇到断线请先确认板端状态。

短差分建议直接用普通连接和 `--mode delta`，可跳过整包压缩和反向建链。大包建议测一次支持 RV01 的 `--turbo`。CLI 记录从请求连接到 BEGIN、从接收到 FINISH、从 FINISH 到 READY 的各段时间。BEGIN 到 READY 包含人工按键等待，RECEIVE 到 READY 更适合比较不同测试者的传输性能。两者均不含重启自检。

The initial link may be stale immediately after a reboot. Only the selected device can be reconnected, at most twice, before BEGIN and before the reverse-link handoff. No data or control command is replayed. For a small patch, normal mode with `--mode delta` skips local full-image compression and the extra radio handshake. The CLI logs connection setup, reception and final verification separately. Compare RECEIVE to READY to exclude human approval. Check first-boot health separately.

## Simulator and device checks

The release workflow builds a simulator application and a separate unsigned
device application. It installs the simulator build on a disposable iPhone
simulator, starts the English and Chinese interfaces and captures both views.
An unsigned app cannot be installed directly on an iPhone. Use the Xcode
project and your own signing team. Keep the app in the foreground for the
entire update. Simulator launch does not exercise the iPhone radio.

<img src="../../docs/images/ios-zh.png" width="300" alt="FastOTA running on an iOS simulator in Simplified Chinese">


### Handoff and capability reads

After a successful command 09 response, the Apple sender releases its initial connection. The board still has its own disconnect timer. Both the disconnect and the subscription from the selected identifier are required before reconnecting. Full transfers without a patch skip the base digest and DP02 reads. The final connection still verifies product, slot capacity and transfer capabilities.

### PE01

Compressed full updates automatically negotiate [PE01](../../docs/protocol.md#pe01-erase-planning) for applications of at least 64 KiB when the device supports it and the link allows a 134-byte control write. Approval starts preparation of the inactive slot. Keep the board powered until READY and verify the trial boot. Older boards and patch updates use the original header.

The macOS CLI uses a dedicated high-priority serial CoreBluetooth queue.
A writable callback resumes the current peripheral directly and still checks
system backpressure. Compression runs separately. SwiftUI sessions keep their
observable state and Bluetooth callbacks on the main queue.
