# FastOTA for coding agents · AI 接入与操作手册

[English checklist](#english-checklist) · [Build and test](#build-and-test) · [API](firmware/components/fastota/include/fastota.h) · [Reference app](firmware/main/main.c) · [GATT protocol](docs/protocol.md)

## 复制给编程助手

> 请按 https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/README.ai.md 把纯蓝牙 A/B OTA 接入当前 ESP-IDF 工程。先检查现有硬件、分区和安全配置，保留项目名、用户数据、业务自检和实体确认。加上软件进入 FBL 的入口，完成本地构建和离线验证。列出修改文件、镜像大小、单槽余量、操作步骤、断连与回滚测试结果。此次只改代码，不烧板、不发布。

## 接入顺序

1. **先查目标工程。** 查看 Git 工作区、顶层和组件 CMake、实际生效的 sdkconfig、分区表、芯片修订版、Flash、BOOT 接线、现有 BLE 和看门狗的所有者。示例基于 ESP-IDF v6.0.2、ESP32-C3 v0.3 以上、4 MiB。对其他组合单独评估。保留签名、加密、防降级和已有数据分区。遇到不兼容布局，先给出迁移与恢复计划。
2. **默认用内嵌版。** 把整个 [fastota 组件](firmware/components/fastota)放到目标工程的 `components/fastota`，或将其路径加入 `EXTRA_COMPONENT_DIRS`。已有同名组件时先比较差异。调用组件的 `idf_component_register` 追加 `PRIV_REQUIRES fastota`，保留其他依赖。随代码保留 [LICENSE](LICENSE)、[NOTICE](NOTICE.md) 和 XZ 的许可。参照 [sdkconfig.defaults](firmware/sdkconfig.defaults) 合并 NimBLE、角色、MTU、缓冲和回滚配置，并检查生成的 sdkconfig。不要直接替换产品配置。
3. **核对 A/B。** 两个等大、互不重叠、起点按 64 KiB 对齐的 `ota_0`、`ota_1`，另有 8 KiB `otadata`。按真实分区表计算 `单槽余量 = 单槽容量 − 未压缩应用字节数`。保留产品原有项目名，每个新版本都要包含升级组件。仅独立 TEST 方案允许业务应用省去 BLE。普通 OTA 不能更换引导程序或分区表。
4. **处理启动与回滚。** 参考 [main.c](firmware/main/main.c)，尽早调用 `fastota_watchdog_boot()`，再消费一次 `fastota_take_request()`。同一已确认版本连续 5 次看门狗复位时，尝试回到同项目、已验证的备用槽。若返回 `FASTOTA_WATCHDOG_LIMIT`，保持输出关闭，只进恢复模式。首次试启动另走 IDF 回滚流程。把 [示例自检](firmware/common/fastota_health.h) 换成有超时的真实业务自检，通过后才调用 `esp_ota_mark_app_valid_cancel_rollback()`。
5. **加软件入口。** 正常启动并通过自检后，从可信任务停掉业务输出，再调用 `fastota_enter_fbl()`。成功会重启，返回 false 表示拒绝。重启后处理前面的请求，在启动其他蓝牙服务之前进入维护。进入 FBL 不代表已同意刷写。
6. **只让一个任务控制维护流程。** 按配置初始化 NVS，调用一次 `fastota_start()`，检查返回值。循环调用 `fastota_poll()` 和 `fastota_snapshot(status, digest)`，保持任务看门狗有效。到 `FASTOTA_CONFIRM` 时显示摘要，保留显示时的完整 32 字节。核对并收到一次新的实体按键后，把同一份摘要交给 `fastota_approve()`。取消用 `fastota_cancel()`。不自动确认、不在空闲或握手时擦备用槽。SHA-256 核对完整性，发布者身份需要独立认证。
7. **编译并交付。** 先跑下方参考测试，再用目标工程原来的构建命令编译业务固件。报告实际的项目名、目标芯片、分区地址、镜像大小、余量、摘要、按键和软件入口。分别标注构建、模拟、真实 BLE、首次启动、断连与回滚的结果。未测项写明未测，保留原始固件和私有日志在本地。

## Build and test

**产品条件检查（RC5）** · 先读[条件检查说明](docs/conditions.md)。使用产品本地可信信号，在应用和 FBL 每次启动时注册 `fastota_set_guard()`。需要强制检查时开启 `CONFIG_FASTOTA_REQUIRE_GUARD=y`。保留原鉴权、按键和回滚。车速、Power Mode、供电及超时阈值由产品定义，输入不可信时拒绝。测试首次擦写前拒绝、校验后禁止选区、READY 后推迟复位，以及断连和漏注册。RC5 源码包包含回调接口和示例。请按产品条件实现并重新编译。

For product interlocks, build from current source and follow [the guard guide](docs/conditions.md#english). Register on every boot, including the loader. Never invent signal values or infer permission from the sender. Keep authentication, local approval and rollback intact. Test refusal before erase, before slot selection, reset deferral, disconnect and missing registration.

**运行中撤销** · 信号变化时由本地监控任务捕获 `fastota_guard_token()` 并及时调用 `fastota_revoke()`。提交前终止本次请求。提交开始后锁住软件复位，恢复时在 READY 重新取号并由本地批准 `fastota_resume_reboot()`。不要跨重启存储编号，也不接受上位机代替设备解除联锁。新接口无需密钥。

The [small source kit](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/download/v1.3.0-rc.5/FastOTA-ESP-IDF.zip) includes the receiver, example, command-line sender and offline tests. Extract it or use a shallow checkout. Run from its root after activating ESP-IDF v6.0.2. Host sanitizer tests use a POSIX shell, Clang or GCC, zlib and, on Linux, OpenSSL development headers. The optional SG01 tests use Python `cryptography`.

以下命令只在本地构建和模拟。先激活 ESP-IDF v6.0.2 环境，进入解压后的源码根目录。最后一条使用模拟设备，无需连接开发板。

```sh
python3 tools/build_firmware.py embedded
python3 -m unittest discover -s tests
sh tests/receiver/run.sh build/embedded/fastota_demo.bin
python3 tools/compress.py --best build/embedded/fastota_demo.bin
(cd clients/desktop && python3 -m fastota --simulate --bin ../../build/embedded/fastota_demo.bin --yes)
```

| Profile / 配置 | Single slot / 单槽 | Application to send / BLE 发送文件 |
|---|---:|---|
| Standard / 通用内嵌 | 1,984 KiB | `build/embedded/fastota_demo.bin` |
| Minimal / 精简，无 XZ 和反向连接 | 1,984 KiB | `build/minimal/fastota_demo.bin` |
| Separate TEST loader / 独立 FBL | 1,792 KiB | `build/application/fastota_app.bin` |
| RB01 preview / XMC-D 专用预发布 | 1,984 KiB | `build/rv-bulk-xmc-d/embedded/fastota_xmcd.bin` |

For generic factory bundles run `python3 tools/build_firmware.py all` then `python3 tools/package_firmware.py`. To prepare optional patches run `python3 tools/pack.py old.bin new.bin --format both`. A full OTA works without a patch. Use the target project's own application for an integrated product.

**RB01 只适用于已验证的 XMC-D。** 先核实 JEDEC `46 40 16`、容量 4 MiB、Flash 修订版和配套引导程序。仅凭 Super Mini 板名无法判断。未确认时选通用版。专用版独立构建，不能将其应用通过 BLE 覆盖通用示例。配套 Android 客户端在支持的 XZ01 整包上提供回连，Mac 保留原 RV01。详见 [RB01](docs/protocol.md#rb01-android-preview)。

```sh
python3 tools/build_firmware.py embedded --xmc-d --rv-bulk
python3 tools/package_firmware.py --rv-bulk
python3 tools/verify_firmware.py dist/FastOTA-C3-rv-bulk-xmc-d.zip
TEST_RV_BULK=1 sh tests/receiver/run.sh build/rv-bulk-xmc-d/embedded/fastota_xmcd.bin
```

### Android BF01, BF02 and TX18

Use the matching Android and receiver builds from the [RC5 prerelease](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5) or build both from the same tag. Leave link preparation enabled. Both links must expose BF01 and [BF02](docs/protocol.md#bf02-for-medium-xz01-images) before using the combined header on XZ01 payloads of 128 to <512 KiB. Older clients and receivers use the standard handshake for that range.

可用 `python3 tools/compress.py app.bin --best` 预制整包。只发与原镜像匹配、通过校验且更小的侧包。优先保留接收缓冲，避免在板端启用需要另一套历史数据的过滤器。不要把调试台架的自动确认带到产品中。

RC5 preselects channels on the initial connection and checks the actual connection interval. Leave the controller power at its default unless the target setup is qualified for +18 dBm. To reproduce the TX18 profile in a separate output directory, use the [TX18 build commands](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/v1.3.0-rc.5/docs/installation.md#bf01-tx18). The same [Android APK](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/download/v1.3.0-rc.5/FastOTA-Android-1.3.0-rc.5-debug.apk) supports either power profile.

默认功率即可使用 BF01 和 BF02。仅在确定硬件和使用环境允许时启用 [TX18](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/v1.3.0-rc.5/docs/installation.zh-CN.md#bf01-tx18)。记录固件和传输字节数，将预热与首次使用分组。用原固件字节数除以 BEGIN 到 READY 毫秒数报告有效 kB/s，用压缩字节数除以数据段毫秒数报告蓝牙速度。报告平均值、最快单次和总次数。

用 `python3 bench/airtime.py 1550184 --interval-us 37500` 估算 BF01 双向 2M 理想数据时间。按自己的压缩载荷替换字节数。上方命令使用原版 IDF 校验循环。复现 RC5 的两个预编译包时，[IDF 6.0.2 分组校验](firmware/experiments/grouped-checksum/README.md)需在构建和打包时分别加 `--grouped-checksum`，打包输出为 `FastOTA-C3-rv-bulk-xmc-d-grouped.zip`。该选项只适用于已验证的 XMC-D RB01 配置，保留所有校验和 IDF 选区流程。

For an offline XMC-D check, extract the default and TX18 release archives under `clients/desktop/default/` and `clients/desktop/tx18/` in a disposable copy of the source kit. The simulator derives its product from the running image. Do not change product checks to make a different board pass.

离线测试 XMC-D 时，在临时源码包的 `clients/desktop/` 下分别解压为 `default/` 和 `tx18/`，让模拟器从原固件读取板型。模拟速度不能当作实板成绩。

```sh
(cd clients/desktop && python3 -m fastota --simulate --simulate-base default/ota/fastota_xmcd.bin --bin tx18/ota/fastota_xmcd.bin --yes)
```

## 实板操作与验收

- **首次安装**按[有线安装手册](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/docs/installation.zh-CN.md#首次有线安装)核实设备、备份并回读校验。只在明确要求操作该设备时写入。引导程序、分区表与应用须来自同一套 `factory/`。未知安全配置或自定义布局不能直接覆盖。
- **日常 OTA** 在示例正常启动后按住 GPIO9 约 1.2 秒再松开，或在 115200 USB 控制台输入 `fbl` 回车。独立 FBL 用 GPIO3 拉低复位并保持至少 2 秒。搜索 `FastOTA-C3`，按设备 ID 选中，发送匹配的完整应用 `.bin`，保留自动压缩。核对 `FastOTA CONFIRM` 的 16 位十六进制摘要，短按 GPIO9 确认。不要发送整片备份、引导程序、分区表或独立加载器。
- **检查结果** 收到 `READY` 只表示校验并选区完成。重启后对照版本、启动槽和 `FastOTA VALID`。传输途中断连从头重试。提交期间断连先查启动槽，避免盲目重发。在可有线恢复的测试板上验证错误项目拒绝、传输中断保留运行槽、未确认试启动回滚和连续五次看门狗复位。不要用模拟结果替代实测速度。

## English checklist

> Integrate FastOTA in this ESP-IDF project using this guide. Preserve its product ID, data, security and local approval. Add a trusted software entry, build locally and test offline. Report changed files, slot headroom, recovery steps and what was actually tested. Do not flash or publish in this task.

1. Inspect the existing CMake, active sdkconfig, chip revision, flash, GPIOs, partitions and BLE ownership. Use the standard embedded profile by default. Stop before a layout migration or a change to signing, encryption or anti-rollback. The RB01 build requires a qualified 4 MiB XMC-D with JEDEC `46 40 16` and matching bootloader. Never cross-flash the two demo products.
2. Add `firmware/components/fastota` under the consumer's `components/` and add `fastota` to the caller's `PRIV_REQUIRES`. Preserve notices. Merge the required NimBLE and rollback options. Verify two equal, non-overlapping, 64 KiB-aligned OTA slots and 8 KiB of OTA data. Check the **uncompressed** app size. Keep the receiver in every embedded update.
3. Follow the startup order in the example. Call `fastota_watchdog_boot()` early, consume `fastota_take_request()` once, stay in recovery with outputs off at the watchdog limit and validate trial apps only after bounded product health checks. Use `fastota_enter_fbl()` from a trusted task with safe outputs. Success restarts into maintenance.
4. Initialize required NVS services and run one BLE owner. Check `fastota_start()`, poll frequently, display the CONFIRM snapshot and pass the exact stored 32-byte digest to `fastota_approve()` only after a fresh local press. Maintain watchdog coverage and publisher authentication. Leave early erasure disabled.
5. Run the offline checks above and build the consumer project. For authorized hardware work, follow the [installation guide](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/blob/main/docs/installation.md). Back up first. Enter the demo with `fbl` over USB or hold BOOT after startup for 1.2 s and release. Select the exact device and matching application, compare 16 hex digits and tap BOOT. Check version, slot and VALID after READY. Report interruption, trial rollback and five-watchdog recovery tests independently.
