# FastOTA · ESP32-C3 Bluetooth LE OTA

**English** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md) · [Español](README.es.md) · [Deutsch](README.de.md)

[Download](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [Install & enter the FBL](docs/installation.md) · [Benchmarks](docs/benchmarks.md) · [Protocol](docs/protocol.md) · [License](LICENSE)

**FT2 source update.** The embedded receiver requests MTU 498, batches intermediate progress notifications and plans inactive-slot erases with [PE01](docs/protocol.md#pe01-erase-planning). Stock builds require physical approval before erasing. [Build from source](docs/installation.md) to use this revision. Earlier release timings apply to the versions tested.

Update an ESP32-C3 over Bluetooth LE alone. FastOTA reconstructs a full image or a delta in the inactive A/B slot while data is arriving. It checks the written bytes, validates the complete image and keeps the previous application available for rollback. No Wi-Fi setup or separate download partition is needed.

## One application file, automatic compression

Select the complete ESP-IDF application `.bin` and leave **Auto** selected. The sender prepares a compressed full image locally. It uses XZ01 or ZL01 when supported and smaller, and can use a matching delta if supplied. A prebuilt `.fxz` is optional. The board verifies the original application after writing it.

We sent the unmodified **372,896 B** embedded release app as **212,448 B** over BLE to a generic C3 receiver. The median was **4.995 s** on a direct Mac connection and **3.121 s** with optional RV01. Each group had three runs over an occupied slot, with no prepared files. [All six runs](bench/results/v1.1-app.csv) reached VALID and matched USB readback. BEGIN to READY excludes discovery, connection and reboot. The isolated receiver approved only listed targets. The shipping example requires a physical press.

In embedded and minimal builds, call [`fastota_enter_fbl()`](firmware/components/fastota/include/fastota.h) from a trusted task. In the demo you can also type `fbl` and press Enter on the local USB console. On the fifth consecutive watchdog reset of a confirmed image, the app invalidates its slot and boots a verified fallback if possible. Without one it stays in recovery. [Integration and limits](docs/installation.md)

## First update

1. Choose the **embedded** [firmware archive](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) for a compatible blank 4 MiB C3. Read the [installation guide](docs/installation.md) and back up existing contents before the initial wired installation.
2. Boot normally. Hold **GPIO9 / BOOT** for at least 1.2 s, then release. The board restarts into the firmware loader (FBL) and advertises `FastOTA-C3`. Keep BOOT released through reset.
3. Scan from the sender. Select the board and the complete target **application** `.bin`. Add an optional `.fxz` compressed image or a matching `.dp2` patch. Choose Auto and start.
4. Compare all 16 hex digits of the target digest on the board console and the trusted sender. Tap GPIO9 to approve. Hold it to cancel before commit.
5. Wait for **READY**, then reboot. Confirm **VALID** on the console after first-boot self-test. An unconfirmed trial can roll back.

| Firmware | Single slot | When to choose it |
|---|---:|---|
| `embedded` | 1,984 KiB | Full features, software maintenance request or BOOT gesture |
| `minimal` | 1,984 KiB | Smaller receiver, RAW, ZL01 and both delta formats |
| `fbl` | 1,792 KiB | Independent 384 KiB TEST partition, no BLE stack in the application. Hold GPIO3 low during reset for 2 s |

The dedicated profile uses a separate bootloader configuration, product ID and partition table. Its confirmation button is still GPIO9. Never transfer the TEST loader or a factory image as an application.

## Fastest settings in our synthetic stress tests

For a **1,894 KiB** bootable target on one 4 MiB C3 and an Apple M4 Mac, the best setting depended on the contents. These are three-run medians from the [release series](docs/benchmarks.md), timed from BEGIN to verified slot selection. The lab used preselected test images. Allow additional time for discovery, manual confirmation, reboot and self-test.

| Workload | Bytes over BLE | Median | Profile |
|---|---:|---:|---|
| Small version change, related data already in the other slot | 43,860 | **2.107 s** | DP02 · generic |
| Full image with highly repetitive tables, blank destination | 296,924 | **4.877 s** | XZ01 · generic |
| Full code mix, occupied destination | 774,368 | **10.008 s** | XZ01 · XMC-D |
| High-entropy image sent uncompressed | 1,939,456 | **22.756 s** | RAW · XMC-D |

The code mix reached 9.916 s in the best of those three trials. The five-second result requires highly compressible data and suitable destination contents. It is not a general full-image guarantee. [Raw measurements](bench/results) include full 1,984 KiB slot tests, a 16-update alternating chain, and RAM-only radio sweeps. Hardware and test boundaries differ across projects.

## Senders

| System | Client | How to start |
|---|---|---|
| Windows and Linux | [Python, Bleak and Qt](clients/desktop/README.md) | Run the unpacked GUI or `fastota-cli` |
| macOS | [SwiftUI and CoreBluetooth](clients/apple/README.md) | Open `FastOTA.app` or run `fastota` |
| Android 8+ | [Native Java](clients/android/README.md) | Install the test APK or build with Gradle |
| iOS 16+ | [SwiftUI and CoreBluetooth](clients/apple/README.md) | Select a signing team in Xcode and build for your device |

<p>
  <img src="docs/images/macos.png" width="39%" alt="macOS native sender">
  <img src="docs/images/desktop-simulation.png" width="41%" alt="Desktop sender running its offline confirmation simulation">
  <img src="docs/images/android-zh.png" width="17%" alt="Android sender in the emulator">
</p>

The Apple client supports optional RV01 reverse connections. Try it for large payloads. For short deltas a normal connection often finishes sooner. All clients negotiate formats and apply cumulative flow control. No sender can bypass the release firmware's local approval.

```sh
./fastota --check --bin new.bin
./fastota --scan --timeout 15
./fastota --device UUID --bin new.bin --reboot
```

For a board advertising RV01, add `--turbo` to the last command. Optional distribution files can be built with `python3 tools/compress.py --best new.bin` and `python3 tools/pack.py old.bin new.bin --format both`.

## How it works

- **FT01** uses one sequence byte per packet, GATT writes without response, bounded in-flight credits and cumulative status notifications. Backpressure and missing notifications are handled without replaying an uncertain write.
- **XZ01** uses LZMA2 with a small RAM window and already verified flash as longer history. **ZL01** uses the C3 ROM inflater. **DP02** copies unchanged regions from the exact running image and applies compressed differences. **DP01** remains available.
- The receiver verifies each write, re-reads the complete output, checks SHA-256 and the ESP image and selects the slot only at the end. Applications must implement their own health check before confirming a trial.

See [building and integration](docs/installation.md#building-and-integrating), [wire format](docs/protocol.md) and [reproduction instructions](docs/benchmarks.md#reproduce). The example is for trusted local updates. A matching digest on its own cannot authenticate a publisher. Review the [trust boundary](docs/installation.md#trust-boundary) before deployment.

## License

[Custom MIT-NC](LICENSE) for original FastOTA work. Source is public for non-commercial use. Commercial use requires separate permission. The non-commercial condition differs from standard MIT and falls outside the [Open Source Definition](https://opensource.org/osd). Third-party components keep their original licenses. See [notices](NOTICE.md).
