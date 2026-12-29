# FastOTA desktop

Windows、Linux、macOS 共用 Python 3.11+ 传输引擎。图形界面支持中英文，命令行可单独安装。升级只使用 BLE。默认自动压缩，直接选择完整的应用 .bin 即可。先用 `--simulate` 运行离线示例，实板请先扫描，再按设备 ID 选择。核对窗口与板上显示的 16 位摘要，按实体确认键。READY 表示已校验并选定启动分区，首次启动自检需另行确认。

## Install and run

Run all commands from `clients/desktop` in an activated Python 3.11+ virtual environment. Use `python -m venv .venv` and activate it with `source .venv/bin/activate` on macOS/Linux or `.venv\Scripts\Activate.ps1` in Windows PowerShell. For CLI only, install `requirements.txt` instead of `requirements-gui.txt`.

```sh
python -m pip install -r requirements-gui.txt
python -m fastota.gui --simulate --zh
python -m fastota --simulate --yes
python -m fastota.gui --en
```

The GUI follows the system language and has a language switch. Scan, choose a specific device, select the complete ESP-IDF application and optionally a delta and `.fxz` sidecar, then start. The GUI disables cancellation at commit. The CLI accepts repeated `--delta` and `--xz` arguments.

```sh
python -m fastota --scan
python -m fastota --device "ID_FROM_SCAN" --bin app.bin --reboot
python -m fastota --device "ID_FROM_SCAN" --bin app.bin --delta app.dp2 --xz app.fxz --mode auto --window 64 --yes --reboot
```

Use the exact platform ID from the first column of the scan. A name is not unique. Only peripherals advertising the FastOTA service are considered. The host checks the chip, ESP descriptor, segments, checksum, embedded hash, exact project name and reported slot capacity. Supply an unsigned, unencrypted ESP32-C3 application with its embedded SHA-256. Do not use a merged flash image, bootloader or partition table.

- `auto` skips recompression for a matching delta up to one eighth of the target size and checks any smaller supplied XZ01. For larger changes it compares the delta against the available full encodings (RAW, ZL01, XZ01) and picks the shortest valid wire stream. Invalid sidecars are reported and the client falls back to another supported encoding.
- `full` chooses the shortest supported full encoding. The client validates a supplied `.fxz`; when none is valid and the board advertises XZ01, it can generate the equivalent CRC32 LZMA2 stream with Python's standard `lzma` module. `raw` forces uncompressed bytes, `zlib` forces ZL01, and `delta` requires a matching DP01/DP02 sidecar. The original application is required in every mode.
- XZ01 is enabled only when the board returns the exact `XZ01` capability. A `.fxz` file contains `XZ01`, the target SHA-256, the wire SHA-256, and the length-prefixed XZ stream. The client checks both sidecar hashes, target length, slot limit, XZ framing, CRC32, LZMA2-only filter, 2 MiB dictionary limit, output digest and trailing data before BEGIN. Decompression validation uses bounded chunks and a fixed decoder memory limit.
- `--yes` skips only the host prompt. Check the first 16 uppercase hex digits of the full file hash against the board before pressing its button. `--reboot` requests immediate reboot after READY. Otherwise the demo reboots after eight seconds.
- `--window` is a packet ceiling. The sender also respects advertised credits, 64 packets for FT01 or 32 for legacy, and the OS write limit minus the prefix. FT01 uses one sequence byte, legacy uses a four-byte offset. Slow or missing notifications trigger uncached reads. No uncertain write is retried.
- Progress counts cumulatively acknowledged wire bytes. `begin_ready_s` includes the button wait and preparation. `receive_ready_s` measures from the first observed RECEIVE through READY, including verification. Final `wire_KiB_s` and `image_KiB_s` use that second interval. Timings exclude discovery and encoding.
- Ctrl+C or Cancel attempts command 04 before commit. After disconnect or failure, inspect the board and start a new session. A lost connection during commit leaves the result unknown. Never infer first-boot success from READY. CLI exits with 0 for success, 1 for an operational failure, 2 for usage errors and 130 for user cancellation.

The board advertises codec capabilities, base identity and slot capacity. The host checks the full base identity, target size, target and wire hashes, zlib/XZ framing, records and slot bounds. The board must enforce the actual base length and verify the reconstructed image. See [FastOTA v1](../../docs/protocol.md).

## Platform notes

- **Windows** uses Bleak's WinRT backend. Enable Bluetooth and grant access if prompted. Run CLI commands from a normal console.
- **Linux** uses BlueZ over D-Bus. Enable the Bluetooth service, grant the account adapter access and install Qt's platform dependencies for the local graphical session. Older BlueZ versions may report only 20 writable bytes. The sender keeps that conservative limit.
- **macOS** uses CoreBluetooth. Permit Bluetooth for the terminal or the bundled app in Privacy & Security. IDs are platform UUIDs. The transport checks the peripheral's write queue before every unacknowledged packet. If it stays blocked for 180 ms, the sender reads Status and waits for all prior data to be acknowledged before using write-with-response for unsent data. It returns to unacknowledged writes when the queue recovers. When queue status is unavailable it uses write-with-response. The app bundle includes both Bluetooth usage descriptions.
- Windows and Linux await each native Bleak write. No parallel GATT writers or fixed per-packet sleeps are used. Throughput depends on the actual adapter, connection interval, MTU and firmware. No Wi-Fi, serial port, cloud service or pairing workflow is needed for the demo.

## Offline checks

执行 `fastota-cli --check-backend` 可检查系统蓝牙组件是否能加载，全程不扫描或连接设备。缺字时界面会加载随包附带的精简字库。若文件名有其他汉字，可安装完整的 Noto Sans CJK。

Run `fastota-cli --check-backend` or `python -m fastota --check-backend` to load the native scanner and client classes. This can identify an incomplete WinRT, BlueZ or CoreBluetooth installation without accessing the radio. An adapter, OS permissions, device discovery and a live transfer still need separate checks. A full system font such as Noto Sans CJK helps display arbitrary file names.


The CLI simulator and unit suite need only the Python standard library. Normal simulation works without Bleak. Only the explicit `--check-backend` diagnostic also loads the native backend during packaging. The synthetic image is for testing the file format and cannot boot. The simulator defaults to `fastota_demo`. Use `--simulate-base old.bin` to set the running image and its product name. The target must have the same product. For an offline XMC-D check, extract the two RC5 archives into separate directories and use the example below.

离线模拟默认使用 `fastota_demo`。用 `--simulate-base` 指定模拟设备的当前应用后，模拟器从该镜像读取项目名。测试 XMC-D 时，将 RC5 默认功率版和 TX18 版分别解压到 `default/` 和 `tx18/`。模拟只检查镜像及协议，不能测量射频性能。

```sh
python -m unittest discover -s tests -v
python -m fastota --simulate --yes --mode raw --reboot
python -m fastota --simulate --yes --mode full
python -m fastota --simulate --simulate-base default/ota/fastota_xmcd.bin --bin tx18/ota/fastota_xmcd.bin --yes
python -m fastota --simulate --simulate-base old.bin --bin new.bin --delta new.dp2 --mode delta --yes
python -m fastota.gui --smoke-test
```

The GUI smoke test starts an offline transfer, exits automatically and returns zero only after READY. For headless runs set `QT_QPA_PLATFORM=offscreen` in the environment. Simulation validates host logic and does not measure BLE throughput or test physical flash, button, reboot or rollback.

## Native packaging

Build separately on each target OS and architecture. The spec builds a console executable in `dist/fastota-cli` and a GUI in `dist/FastOTA`, plus `dist/FastOTA.app` on macOS. Keep the whole output directory together. On macOS distribute the app bundle for GUI use. Paths can be relocated with PyInstaller's `--distpath` and `--workpath` options.

```sh
python -m pip install -r requirements-build.txt
python -m PyInstaller --noconfirm FastOTA.spec
```

Run the packaged CLI with `--simulate --yes` and the GUI with `--smoke-test` before testing live hardware. The spec does not provision a distribution signing identity or notarization.

The GUI loads Qt, PySide6 Essentials and Shiboken6 as shared libraries under LGPLv3. The build includes [notices and license texts](licenses/NOTICE.txt) and dependency metadata. Preserve the notices, permit library replacement and debugging of modifications, and provide the corresponding sources for the exact libraries shipped along with applicable third-party notices when redistributing binaries. Archive the matching Qt and Qt for Python sources with the release. The CLI omits Qt.

## Fallback typeface and rendering checks

The GUI first asks the operating system to shape both English and Simplified
Chinese text. When glyphs are unavailable, it loads two small, renamed static
subsets of [Noto Sans SC](https://github.com/google/fonts/tree/a85815a42757630ce188fdad368c2dfc444d4773/ofl/notosanssc).
These cover the interface text. Unusual file names and device names may still
need system fonts. The subsets retain the [SIL Open Font License](licenses/OFL-NotoSansSC.txt).
The CLI and C3 firmware do not use these fonts.

To rebuild after changing UI strings, use a separate Python environment with
`fonttools==4.69.1`. Download the upstream `NotoSansSC[wght].ttf` from the
pinned revision and run the following command from the repository root.
The tool verifies the upstream SHA-256 before creating either subset.

```sh
python tools/subset_desktop_font.py '/path/to/NotoSansSC[wght].ttf'
```

For a local packaging check run the GUI with `--smoke-test --fallback-font --zh`.
The test checks actual laid-out glyphs and runs an offline update. To save the
initial view, add `--snapshot /path/to/new.png` using an unused file name.

### PE01

Compressed full updates automatically negotiate [PE01](../../docs/protocol.md#pe01-erase-planning) for applications of at least 64 KiB when the device supports it and the link allows a 134-byte control write. Approval starts preparation of the inactive slot. Keep the board powered until READY and verify the trial boot. Older boards and patch updates use the original header.
