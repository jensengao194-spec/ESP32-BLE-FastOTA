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

**Embedded or minimal.** After the app starts, hold BOOT (GPIO9 low) for at least 1.2 seconds and release it. The app resets itself into maintenance. In your own application a trusted local menu can call `fastota_request_restart()`. The request uses one-shot RTC memory. Read it once with `fastota_take_request()` in the new boot, finish any trial self-test and then enter maintenance. A power cycle clears the request. See [main.c](../firmware/main/main.c).

**Dedicated.** Use the supplied TEST-aware bootloader. Pull GPIO3 low before releasing RESET, keep it low for at least two seconds after release, then release GPIO3. A normal reset with GPIO3 high returns to the selected app. This is independent of application code. A standard BOOT button wired to GPIO9 cannot substitute for GPIO3. See [the dedicated layout](../firmware/partitions.fbl.csv) and [application example](../examples/application).

**Both.** Scan for `FastOTA-C3` and select your board. A host may initially display a cached name such as `nimble`. Match the service and device identifier and check the console digest before pressing the button. Pick the complete target application from `ota/` plus any optional sidecars. Never send a merged factory image, the bootloader, a partition table, or the TEST image. A dedicated receiver expects project `fastota_app`. Embedded receivers expect `fastota_demo`. Give separate products distinct project names.

Start the transfer. When the console prints `FastOTA CONFIRM`, compare **all 16 hex digits** with the trusted host. On a match, release GPIO9, wait for it to settle, then briefly press and release GPIO9 (around 0.2 seconds). A button already held when CONFIRM appeared cannot approve. Hold for 1.2 seconds to cancel before commit. Idle and error exit after two minutes. Approval expires in two minutes. Receive inactivity times out after 30 seconds.

`READY` means independent verification and slot selection finished. Request reboot or let the 8-second timer expire. The new app must report `FastOTA VALID` after self-test. An unconfirmed trial reset triggers rollback. If interrupted, check which slot is running and restart with a new approval. A disconnect during commit has an unknown outcome until the boot choice is checked.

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
