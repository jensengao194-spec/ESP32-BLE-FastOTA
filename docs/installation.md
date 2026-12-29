# Installing FastOTA and entering the FBL

[中文说明](installation.zh-CN.md) · [Wire format](protocol.md) · [Measurements](benchmarks.md)

The FBL is the BLE firmware loader. It runs as an ESP-IDF application. The ROM and second-stage bootloader still choose and validate the boot image. Updates use GATT only. USB supplies power, a trusted local display for the example, and a recovery path.

## Choose the layout before flashing

The supplied configurations target an ESP32-C3 with 4 MiB flash, DIO at 80 MHz, a usable GPIO9 button and USB Serial/JTAG. The release build requires C3 revision v0.3 or newer. Verify the wiring and chip revision before use. Change the button Kconfig and pin initialization together for another board. Keep GPIO9 high through reset unless intentionally entering the ROM serial loader.

| Profile | What runs in each A/B slot | A / B offsets | Room per application | Enter maintenance |
|---|---|---|---:|---|
| `embedded` | `fastota_demo` with XZ01 and RV01 | `0x10000` / `0x200000` | 1,984 KiB | Hold GPIO9 after boot |
| `minimal` | `fastota_demo` without XZ01 or RV01 | Same | 1,984 KiB | Hold GPIO9 after boot |
| `fbl` | `fastota_app` without the BLE stack | `0x10000` / `0x1d0000` | 1,792 KiB | Pull GPIO3 low during reset |

The first two layouts share a product ID. Installing a minimal image over an embedded image removes XZ01 and RV01 on the next boot. A subsequent upgrade can still use RAW, ZL01, DP01 or DP02. Both slots include the loader on these profiles. Include it in **every new firmware**.

The dedicated layout keeps one `fastota_fbl` image at `0x390000` in the 384 KiB TEST partition. Only the application is updated over BLE. Both layouts keep `otadata` at `0x3f0000` and use the IDF rollback bootloader. No compressed file or patch partition is required. A 1,894 KiB app fits only the embedded layouts. The dedicated layout is a different initial installation. Never switch layouts via BLE.

## XMC-D preview

The [Android RC5 preview](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5) has the embedded partition map and a separate product name, `fastota_xmcd`. Use the default-power archive `FastOTA-C3-XMC-D-rc5-Default.zip` only on a qualified 4 MiB XMC-D with JEDEC `46 40 16`. Verify the flash revision and suspend support **before writing**. The application checks the ID again at receiver startup, after the flash driver has already started. A Super Mini label alone is insufficient. Keep the generic firmware if unsure.

Use the matching factory files for the first wired installation. For another RB01 update select `ota/fastota_xmcd.bin` and leave compression on. The [matching Android app](../clients/android/README.md#rb01) offers a reverse link for XZ01. Uncheck it for direct BLE. Mac Turbo retains RV01. See [build and test commands](../README.ai.md#build-and-test).

### RC5 transfer and verification

Use the matching Android app and receiver from RC5 for [BF02](protocol.md#bf02-for-medium-xz01-images). With a compatible XMC-D setup the board can begin the first 64 KiB erase while waiting for DATA, after approval and the installation guard. The active slot stays selected until verification. [Grouped checksums](../firmware/experiments/grouped-checksum/README.md) are enabled in both RC5 XMC-D packages. To build them from source, select `--grouped-checksum` with the pinned ESP-IDF 6.0.2 source.

For a prebuilt image, `python3 tools/compress.py --best app.bin` compares up to five LZMA2 settings offline, including BT3 match searches. Supply the resulting `.fxz` together with the original `.bin`. This keeps the standard XZ01 format and C3 memory budget. For ordinary on-phone updates just select the application.

### BF01 TX18

The standard build keeps the controller default. The experimental `FastOTA-C3-XMC-D-rc5-TX18.zip` bundle requests +18 dBm only on a BF01 return connection. Verify antenna gain, power supply, board rating and the applicable RF limits before using this option. Use separate output directories for both builds. The stock APK works with either.

```bash
python3 tools/build_firmware.py embedded --xmc-d --rv-bulk --rv-tx18 --grouped-checksum
python3 tools/package_firmware.py --rv-bulk --grouped-checksum --build-root build/tx18 --output dist/tx18
python3 tools/verify_firmware.py dist/tx18/FastOTA-C3-rv-bulk-xmc-d-grouped.zip
```

## First installation on a blank development board

From the project root, check the archive before extraction with `python3 tools/verify_firmware.py FastOTA-C3-embedded.zip` or the corresponding filename. This checks offsets, partition table, application identity, embedded checksums, XZ output and file manifest. Verify the origin of the archive separately.

1. Get one [release archive](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) named `FastOTA-C3-PROFILE.zip`, extract it to a new directory and check its `SHA256SUMS`. Confirm `factory/layout.json` matches your board and desired profile. Use an unprovisioned development C3. Stop if Secure Boot, flash encryption, a custom partition map or required user data is present. This example does not migrate those configurations.
2. If the board has contents, preserve a full readout before any modifications. Keep the backup private. Check that a known-good USB recovery connection is available. Replace `PORT` with the serial port. Examples are `/dev/ttyACM0` and `COM5`.

```sh
python -m esptool --chip esp32c3 -p PORT flash-id
python -m esptool --chip esp32c3 -p PORT read-flash 0 0x400000 original.flash
python -m esptool --chip esp32c3 -p PORT verify-flash 0 original.flash
```

3. From the extracted **factory** directory use esptool v5. This writes the bootloader, partition table, boot selection, A and the optional TEST image at the offsets in that archive. It replaces the current installation. Use the supplied argument file as a unit. Do not run `idf.py flash` on the dedicated loader project, which would put the wrong image in A.

```sh
python -m esptool --chip esp32c3 -p PORT write-flash "@flash_args"
```

4. Power-cycle with both buttons released. Open the USB Serial/JTAG console at 115200. Avoid resetting the board when attaching a monitor. The application starts normally and BLE stays off until maintenance is requested.

## Enter, approve and verify

**Embedded or minimal.** Boot normally. On the local USB Serial/JTAG console at 115200, type the lowercase line `fbl` and press Enter. Alternatively hold BOOT (GPIO9 low) for at least 1.2 seconds and release it before reset. The USB command is enabled in the v1.1 sample. Disable `CONFIG_FASTOTA_USB_COMMAND` for applications that own this console. Entry never authorizes a transfer.

A trusted task can request maintenance after stopping normal outputs and confirming a healthy boot.

```c
#include "fastota.h"

bool enter_maintenance(void) {
    return fastota_enter_fbl();
}
```

Success restarts the chip immediately. A rejected call returns false, e.g. from an ISR, during maintenance, on a pending trial, or if the running and selected slots differ. A fresh installation with blank OTA data may request entry from ota_0. The older `fastota_request_restart()` is a void wrapper. On boot call `fastota_watchdog_boot()` early, then consume `fastota_take_request()` once. The two-word RTC request is valid only on a software reset into the same slot. Honor it after the usual boot checks. See [main.c](../firmware/main/main.c).

**Dedicated.** Use the supplied TEST-aware bootloader. Pull GPIO3 low before releasing RESET, keep it low for at least two seconds after release, then release GPIO3. A normal reset with GPIO3 high returns to the selected app. This is independent of application code. A standard BOOT button wired to GPIO9 cannot substitute for GPIO3. See [the dedicated layout](../firmware/partitions.fbl.csv) and [application example](../examples/application).

**Both.** Scan for `FastOTA-C3` and select your board. A host may initially display a cached name such as `nimble`. Match the service and device identifier and check the console digest before pressing the button. Pick the complete target application `.bin` from `ota/`. Auto compression is on by default. A matching patch or prebuilt `.fxz` is optional. A receiver without a suitable codec can use RAW. Never send a merged factory image, the bootloader, a partition table, or the TEST image. A dedicated receiver expects project `fastota_app`. Generic embedded receivers expect `fastota_demo`. The XMC-D preview expects `fastota_xmcd`. Give separate products distinct project names.

Start the transfer. When the console prints `FastOTA CONFIRM`, compare **all 16 hex digits** with the trusted host. On a match, release GPIO9, wait for it to settle, then briefly press and release GPIO9 (around 0.2 seconds). A button already held when CONFIRM appeared cannot approve. Hold for 1.2 seconds to cancel before commit. Idle and error exit after two minutes during ordinary maintenance. Recovery mode stays active. Approval expires in two minutes. Receive inactivity times out after 30 seconds.

`READY` means independent verification and slot selection finished. Request reboot or let the 8-second timer expire. The new app must report `FastOTA VALID` after self-test. An unconfirmed trial reset triggers rollback. If interrupted, check which slot is running and restart with a new approval. A disconnect during commit has an unknown outcome until the boot choice is checked.

## Five consecutive watchdog resets

Call [`fastota_watchdog_boot()`](../firmware/components/fastota/include/fastota_watchdog.h) at the beginning of each application boot. Keep the task watchdog subscribed and feed it only from a healthy event loop. The sample enables the interrupt and task watchdogs with a five-second task timeout and panic on failure. A reset before the app reaches this hook cannot be counted here. An unconfirmed trial still follows ESP-IDF rollback after the first failure.

The RTC record tracks consecutive task, interrupt or other watchdog resets for the same slot and build. A different build, ordinary reset, power cycle or brownout breaks a streak below five. At five the guard checks for a confirmed sibling of the same project. ESP-IDF must verify it before marking the failing slot INVALID and rebooting into the sibling. No app bytes are erased by the switch. If the sibling is missing or invalid, the guard returns `FASTOTA_WATCHDOG_LIMIT`. Keep outputs off and enter recovery only. The sample holds this state across warm resets. Without a safe peer this quarantine uses RTC memory and can clear on power loss. With the dedicated profile, hold GPIO3 during reset to enter the TEST loader. See [the application example](../examples/application/main/main.c), [watchdog configuration](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/wdts.html) and [ESP-IDF rollback](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/ota.html).

## Building and integrating

Activate [ESP-IDF v6.0.2](https://github.com/espressif/esp-idf/releases/tag/v6.0.2) with the C3 toolchain. Run these commands from the repository root.

```sh
python3 tools/build_firmware.py all
python3 tools/package_firmware.py
python3 tools/compress.py --best build/embedded/fastota_demo.bin
python3 tools/pack.py old.bin new.bin --format both
```

`dist/` contains the three generic archives. `application` is built separately and paired with `fbl`. Use `--build-root` to store builds elsewhere. The encoder uses Python's standard library. Installing `bsdiff4==1.4.4` also enables a moving-offset matcher. Auto compares its output with a bounded linear patch. Ship the original binary alongside its `.fxz` and one `.dp2` per compatible base. A `.dp` offers DP01 compatibility. Prepare sidecars at release time to avoid phone-side compression delays.

The optional `python3 tools/build_firmware.py embedded --xmc-d` build uses MTU 498 and flash auto-suspend. Use it only after qualifying the flash, its revision and both bootloaders. Our tested board reported JEDEC `46 40 16`. Do not extrapolate from a similar product name, force XMC-C suspend, or substitute the tuned binary into a generic factory package. Review the [IDF flash driver](https://github.com/espressif/esp-idf/blob/v6.0.2/components/spi_flash/spi_flash_chip_generic.c) and re-run interruption and rollback tests on each hardware revision.

For product integration use [the component](../firmware/components/fastota), enable rollback in the bootloader and applications, preserve the two-slot layout and run exactly one maintenance task. Put outputs in a safe state, stop other BLE users, initialize the required NVS services and call `fastota_start()` once. Poll `fastota_poll()` frequently. Display the digest from `fastota_snapshot()` and pass the same 32-byte value to `fastota_approve()` on fresh local confirmation. Do not block Bluetooth callbacks on flash I/O. Replace the [example health check](../firmware/common/fastota_health.h) with real board diagnostics and a bounded timeout. Keep a known-good slot and a wired recovery path while validating power loss.

## Trust boundary

The example has no peer pairing requirement. SHA-256, product checks and local approval guard against damage and accidental selection. A hostile sender can supply a different image and its matching hash. Authenticate your release source independently. For deployments requiring signed updates or anti-rollback, integrate the appropriate IDF image verification, signing and provisioning process and retest the parsers and boot chain. Stock host tools accept the illustrated ESP-IDF image format with an appended SHA-256. See [ESP-IDF OTA and rollback](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32c3/api-reference/system/ota.html).
