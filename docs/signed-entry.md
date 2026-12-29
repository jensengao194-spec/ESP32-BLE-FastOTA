# Signed entry from a running application (SG01)

[中文说明](#中文说明) · [Standard installation](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/docs/installation.md) · [Wire protocol](protocol.md)

Use this optional **embedded** build on a controlled bench when the BOOT button is hard to reach. The Python sender signs a fresh board challenge and the complete target digest, waits for a software restart and sends one compressed full update. A scan alone cannot authorize writing. Official downloads use the button and contain no shared signing key. The desktop GUI and native phone apps still use manual entry.

## Provision one test board

Use a compatible 4 MiB C3 and ESP-IDF 6.0.2. Check your backup and wired recovery first. These shell examples run from the repository root. Use a separate Python 3.11+ environment for the sender. The key directory must be new and outside the checkout. Protect it with local access controls, especially on Windows. The private PEM is unencrypted. Keep it off the board, public repositories and shared build machines.

```sh
python3 -m venv ../fastota-sender
. ../fastota-sender/bin/activate
python -m pip install cryptography -r clients/desktop/requirements.txt
python tools/signed_update.py --generate "$HOME/.fastota-lab"
deactivate
```

In an activated ESP-IDF terminal, use only the public point.

```sh
python tools/build_firmware.py embedded --signer-public "$HOME/.fastota-lab/public.sec1"
```

The application is `build/signed/embedded/fastota_demo.bin`. On a compatible board already running the stock embedded demo, install that application with the **ordinary, physically approved** OTA procedure. On a blank board, follow the [backup steps](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/docs/installation.md#first-installation-on-a-blank-development-board), then use `python -m esptool --chip esp32c3 -p PORT write-flash "@flash_args"` from `build/signed/embedded`. Replace PORT with your serial device. This overwrites boot and partition data.

## Send an update

After the signed build has started and passed its health check, use the sender environment. Replace DEVICE_ID with the exact platform ID and new.bin with a trusted application. Check the version and full SHA-256 before typing YES.

```sh
. ../fastota-sender/bin/activate
python tools/signed_update.py --scan
python tools/signed_update.py --device DEVICE_ID --key "$HOME/.fastota-lab/signer.pem" --bin new.bin
```

Keep signed entry and the intended key in each new build to retain this feature. Installing a stock image restores manual-only operation. Check the serial console for VALID after reboot. After disconnect or timeout, check the running image first. Start a fresh request from normal mode. Do not resend individual frames.

## Integration limits

[Operating conditions](conditions.md#english) apply to SG01 as well as local entry. Register the guard on each boot. The Python sender reports a refusal from Status if the board remains connected after the signed request. A refused request needs a fresh connection and signature. SG01 and the XMC-D RB01 profile remain separate build options.

The listener uses the BLE stack and receiver buffer in normal mode. It requires exclusive ownership of NimBLE. In your application, complete trial and watchdog checks, call `fastota_start_listener()` once, then call `fastota_poll_listener()` only from a task that can safely restart. Interlock any real outputs before polling and keep them safe through reset. Use the existing maintenance loop after `fastota_take_request()`. Manual entry remains available.

SG01 authorizes one digest for a single handoff. It does not authenticate the board to the sender, provide link encryption, prevent relay or enforce version monotonicity. A nearby client can interrupt service. The ordinary local button path can install a different application. Use a dedicated key per trust domain. Configure secure boot, transport security and anti-rollback separately as appropriate. No end-to-end physical SG01 measurement is claimed.

## 中文说明

签名通过后仍要满足[设备运行条件](conditions.md)。拒绝时应用继续运行，Python 上位机读取并显示原因。处理后重新连接并签名。SG01 和 XMC-D 的 RB01 极速配置仍分别构建。

SG01 适合不方便按 BOOT 的受控台架。官方安装包仍需按键，只有自行配置公钥的内嵌版本才会在正常运行时监听签名请求。当前通过 Python 工具使用，手机和桌面图形界面仍走手动流程。

1. 按上方命令在仓库外生成密钥。私钥 `signer.pem` 未加密，只留在可信签名机。构建机只需要公钥 `public.sec1`。
2. 已装通用内嵌版的板子，先用原来的按键流程安装 `build/signed/embedded/fastota_demo.bin`。空板先按[安装手册](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/docs/installation.zh-CN.md)备份，使用同一构建目录的 `flash_args` 有线安装。
3. 自检通过后运行上面的扫描和发送命令。核对设备、版本和完整摘要，输入 YES。工具会等待板子重启、重连并传输整包。看到 READY 后仍需确认新应用启动并输出 VALID。
4. 后续应用也要保留签名入口和正确公钥。刷回普通版会恢复按键升级。中途断开先检查启动状态，再从正常模式重新发起。

签名仅授权本次镜像，不能认证设备身份，也不防中继或降级。正常模式会占用蓝牙栈和接收缓冲。接入实际产品时，必须先使输出进入安全状态，确保可以随时复位。手动升级仍可用。签名直升已做离线验证，尚未做实板端到端验收。
