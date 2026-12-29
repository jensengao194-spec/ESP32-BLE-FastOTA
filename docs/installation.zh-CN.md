# FastOTA 接入与 FBL 操作手册

[English](installation.md) · [协议](protocol.md) · [实测与复现](benchmarks.md)

FBL 是负责蓝牙升级的固件加载程序。ESP32-C3 仍由 ROM 和 ESP-IDF 二级引导程序启动。应用包、压缩包和差分包全部走 BLE。USB 用于首次安装、查看板端摘要、供电和有线救援。

## 先按应用大小选分区

示例面向 4 MiB Flash 的 ESP32-C3，DIO 80 MHz，使用 USB Serial/JTAG 控制台。发布版要求芯片修订版 v0.3 或以上。先核实芯片版本、Flash 和引脚。换板时同步修改按键配置和硬件接线。

| 配置 | 单个 A/B 应用槽 | A / B 起始地址 | FBL 位置 | 接收的项目名 |
|---|---:|---|---|---|
| embedded | 1,984 KiB | `0x10000` / `0x200000` | 每个应用都带完整接收端 | `fastota_demo` |
| minimal | 1,984 KiB | 同上 | 每个应用带精简接收端 | `fastota_demo` |
| fbl | 1,792 KiB | `0x10000` / `0x1d0000` | `0x390000` 起的 384 KiB TEST 分区 | `fastota_app` |

1,894 KiB 镜像请选择前两种。独立 FBL 能让业务应用省掉整套蓝牙栈，但同一颗 4 MiB Flash 要给它留出空间。两种布局的 `otadata` 都从 `0x3f0000` 开始。接收端直接写非运行槽，无需压缩包暂存分区。

内嵌版所有后续应用都要保留升级入口。minimal 支持 RAW、ZL01、DP01、DP02，删去 XZ01 和 RV01。它和 embedded 可以互相更新，重启后以新版本能力为准。独立模式仅通过蓝牙更新业务应用，禁止把加载器本身当应用发送。不能用普通 OTA 改分区布局。

## XMC-D 加速预发布版

[安卓 RC5 预发布版](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5)沿用内嵌版 A/B 布局，项目名单独设为 `fastota_xmcd`。仅在已验证的 4 MiB XMC-D 上用默认功率包 `FastOTA-C3-XMC-D-rc5-Default.zip`。**写入前**确认 JEDEC 为 `46 40 16`，并核实 Flash 修订版和挂起支持。板子印有 Super Mini 不足以判断兼容。接收端会再次检查 ID，但 Flash 驱动在此之前已经初始化。不能确认时请用通用版。

首次安装按下方步骤用同包的 `factory/` 有线刷入。以后选 `ota/fastota_xmcd.bin`，开启自动压缩。[配套安卓客户端](../clients/android/README.md#rb01)可在 XZ01 整包上尝试回连，取消勾选后使用直连。Mac 极速模式保留 RV01。参见[构建与测试](../README.ai.md#build-and-test)。

### RC5 传输与校验

使用配套的 RC5 安卓端与接收端即可使用 [BF02](protocol.md#bf02-for-medium-xz01-images)。符合条件的 XMC-D 设备在确认并通过安装条件检查后，可利用等待首包的时间擦除备用区首个 64 KiB 块。只连接和选文件不会擦除。验证完成之前仍从当前分区启动。[分组校验](../firmware/experiments/grouped-checksum/README.md)已在两个 RC5 专用包中启用。自行构建时需使用指定的 ESP-IDF 6.0.2 源码，并加上 `--grouped-checksum`。

准备发版时可运行 `python3 tools/compress.py --best app.bin`，离线比较最多五种 LZMA2 设置，包括两种 BT3 匹配搜索。将生成的 `.fxz` 和原 `.bin` 一起选入。线格式仍为 XZ01，板端无需增加内存。日常用手机直接选择应用文件即可。

### BF01 TX18

常规版沿用控制器默认功率。`FastOTA-C3-XMC-D-rc5-TX18.zip` 实验版仅在 BF01 反向连接上请求 +18 dBm。请先核实板卡规格、天线增益、供电和当地射频限制。两个版本放在不同目录，使用相同的安卓 APK。

```bash
python3 tools/build_firmware.py embedded --xmc-d --rv-bulk --rv-tx18 --grouped-checksum
python3 tools/package_firmware.py --rv-bulk --grouped-checksum --build-root build/tx18 --output dist/tx18
python3 tools/verify_firmware.py dist/tx18/FastOTA-C3-rv-bulk-xmc-d-grouped.zip
```

## 首次有线安装

可先在源码根目录执行 `python3 tools/verify_firmware.py FastOTA-C3-embedded.zip`，按实际包名修改参数。工具离线检查烧录地址、分区、应用身份、校验值、解压结果和文件清单。它不能单独证明下载来源。

1. 从[发布页](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest)取一个 `FastOTA-C3-配置名.zip`。在独立目录解压，核对 `SHA256SUMS` 和 `factory/layout.json`。只在匹配的开发板上试用。已有安全启动、Flash 加密、特殊分区或重要数据的产品，先做专门迁移方案。
2. 确认 USB 救援可用。有旧内容先完整备份并校验，备份只保存在本地。下方使用 esptool v5，`PORT` 替换为实际串口。示例为 4 MiB Flash。

```sh
python -m esptool --chip esp32c3 -p PORT flash-id
python -m esptool --chip esp32c3 -p PORT read-flash 0 0x400000 original.flash
python -m esptool --chip esp32c3 -p PORT verify-flash 0 original.flash
```

3. 确认要重新安装后，在这套包的 **factory** 目录执行下方命令。它会覆盖引导程序、分区表、A 槽和选槽数据，独立版还会写 TEST。禁止混用不同包的文件。不要直接在独立 FBL 工程执行 `idf.py flash`，加载器会被放到错误的位置。

```sh
python -m esptool --chip esp32c3 -p PORT write-flash "@flash_args"
```

4. 松开所有按键，重新上电，打开 115200 的 USB Serial/JTAG 控制台。正常运行时示例不启动蓝牙。进入维护模式后才会广播。

## 怎样切到 FBL

**内嵌版或精简版**　应用正常启动后，在 115200 的本地 USB Serial/JTAG 控制台单独输入小写 `fbl` 后回车。也可以按住 BOOT（GPIO9 拉低）至少 1.2 秒，松开后自动软复位。复位时不要按住 BOOT。v1.1 示例默认开启 USB 命令，业务程序占用串口时可关闭 `CONFIG_FASTOTA_USB_COMMAND`。这两种入口都不会代替升级确认。

业务程序可在可信任务中先关闭业务输出，确认应用已通过自检，再调用接口。

```c
#include "fastota.h"

bool enter_maintenance(void) {
    return fastota_enter_fbl();
}
```

成功会立即软复位。拒绝时返回 false，例如中断上下文、升级已在运行、首次试启动待确认、运行槽与选中槽不一致。初装且 otadata 为空时可从 ota_0 请求。旧接口 `fastota_request_restart()` 仍可用，但不返回拒绝原因。应用启动时先调用 `fastota_watchdog_boot()`，再用 `fastota_take_request()` 读取并清除请求。请求只使用两个 RTC 内存字，要求软复位且槽位一致。完成首次启动检查后才进入普通维护模式。见 [main.c](../firmware/main/main.c)。

**独立版**　首次安装须使用同一套包里的 TEST 引导程序。先将 GPIO3 拉低，再复位。释放 RESET 后继续拉低 GPIO3 至少 2 秒，再松开 GPIO3。要回到业务应用，保持 GPIO3 高电平复位。GPIO9 仍是升级确认键。参见[独立分区表](../firmware/partitions.fbl.csv)和[业务应用示例](../examples/application)。

## 更新与验证

1. 用上位机搜索 `FastOTA-C3`，按标识确认开发板。系统可能暂时显示缓存的旧名称，例如 `nimble`。请按服务和设备标识核对，确认前再比对摘要。选 `ota/` 里的完整目标应用 `.bin`，默认自动压缩。老接收端没有兼容编码或压缩无收益时回退到原包。需要时附加配套的 `.fxz`、`.dp2` 或 `.dp`。不要发送整片 Flash、引导程序、分区表或 `fastota_fbl.bin`。
2. 点击开始。板端打印 `FastOTA CONFIRM` 后，核对可信上位机和板端显示的 **16 位十六进制摘要**。一致时先松开 GPIO9，然后重新短按约 0.2 秒并松开。一直按住不会自动同意。摘要不一致时中止操作。
3. 提交前可长按 GPIO9 约 1.2 秒取消。确认等候上限 120 秒，接收连续 30 秒没数据会中止。普通维护时空闲或报错两分钟后自动退回应用。故障恢复模式持续等待修复。中断后重新确认并从头发送，板端会重新比较已写的扇区。
4. `READY` 表示已完成写入、独立回读校验和选槽。此时可立即请求重启，或等 8 秒自动重启。首次运行自检通过后，控制台才会打印 `FastOTA VALID`。若在提交瞬间掉线，先查实际启动槽和版本。试启动未确认就再次复位会触发回退。

## 连续五次看门狗复位

在每个业务应用启动时尽早调用 [`fastota_watchdog_boot()`](../firmware/components/fastota/include/fastota_watchdog.h)。示例开启任务和中断看门狗，主任务订阅任务看门狗，超时 5 秒触发 panic。只在业务循环正常推进时喂狗。启动后尚未执行到该接口就复位的故障无法在这里累计。新槽试启动未确认就失败时，仍由 ESP-IDF 立即回退。

同一槽位、同一编译版本的任务、中断或其他看门狗复位连续累计。未满五次时，普通复位、换槽、换版本、断电或欠压会打断计数。第 5 次检查另一槽是否同项目、已确认且能通过 ESP-IDF 的镜像校验。通过后将故障槽标为 INVALID，重启到备用槽，保留原镜像。若无可用备用槽，接口返回 `FASTOTA_WATCHDOG_LIMIT`。此时必须保持业务输出关闭，只允许恢复。示例在热重启后仍留在恢复状态。无备用槽时隔离标志仅存 RTC，掉电后可能清除。独立版按前述 GPIO3 步骤进 TEST 加载器。见[回滚示意图](images/ota-guard.zh-CN.svg)、[看门狗配置](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/wdts.html)和[乐鑫 OTA 文档](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/ota.html)。

## 制包与集成

激活 [ESP-IDF v6.0.2](https://github.com/espressif/esp-idf/releases/tag/v6.0.2) 的 C3 环境，在仓库根目录运行。最后两行以手中的新旧版本为例。

```sh
python3 tools/build_firmware.py all
python3 tools/package_firmware.py
python3 tools/compress.py --best new.bin
python3 tools/pack.py old.bin new.bin --format both
```

`dist/` 中有三套通用安装包。建议发版时提前做好压缩和差分。`.fxz` 随新版提供，每个可升级旧版本各做一份 `.dp2`，需要兼容 DP01 时再带 `.dp`。仅使用 Python 标准库就能做线性差分。可选安装 `bsdiff4==1.4.4`，工具会多尝试一种能匹配代码位置变化的方法并选择较小结果。

仅在芯片、Flash 修订和引导程序均已验证的硬件上考虑 `python3 tools/build_firmware.py embedded --xmc-d`。该选项启用 Flash 自动挂起与 MTU 498。实测板 JEDEC 为 `46 40 16`。不要对 XMC-C 强制开启挂起，也不要把这个可选构建混进通用包。每个硬件版本都需要重新测断连、复位和回滚。参见 [ESP-IDF Flash 驱动](https://github.com/espressif/esp-idf/blob/v6.0.2/components/spi_flash/spi_flash_chip_generic.c)。

产品集成可直接使用 [fastota 组件](../firmware/components/fastota)。先将业务输出切入安全状态，停掉其他蓝牙使用者，按配置初始化 NVS。单独的维护任务调用一次 `fastota_start()`，频繁执行 `fastota_poll()`。从 `fastota_snapshot()` 读取摘要显示给用户，收到新的实体确认后，将同一份 32 字节摘要交给 `fastota_approve()`。在引导程序和应用同时启用回滚，将[演示自检](../firmware/common/fastota_health.h)替换为带超时的实际板级自检。

示例默认无需配对。SHA-256 能检查数据完整性，无法证明发布者身份。只接受来自可信发布渠道的镜像。需要固件签名、防降级或 Flash 加密的产品还要单独接入安全启动、密钥和签名流程，并验证兼容性。参见 [ESP-IDF OTA 文档](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32c3/api-reference/system/ota.html)。
