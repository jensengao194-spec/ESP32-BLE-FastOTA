# FastOTA · ESP32-C3 纯蓝牙 OTA

[English](README.md) · **简体中文** · [日本語](README.ja.md) · [Español](README.es.md) · [Deutsch](README.de.md)

[下载固件和上位机](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [安装和切换到 FBL](docs/installation.zh-CN.md) · [实测数据](bench/results) · [协议](docs/protocol.md) · [授权](LICENSE)

只用 BLE 就能更新 ESP32-C3。接收端边收、边解压或重建、边擦写、边回读校验。新镜像写入 A/B 中的非运行槽，校验通过才切换，下次启动自检失败可回滚。设备无需接入 Wi-Fi，也不用给压缩包留暂存分区。

## 本项目实测最快的 ESP32-C3 蓝牙 OTA 配置

在一块 4 MiB C3 与一台 Apple M4 Mac 上，用 **1,894 KiB** 的可启动测试镜像测了下列场景。表中是[发布候选批次](docs/benchmarks.md)每组 3 次的中位数，计时从 BEGIN 到板端校验并选槽完成的 READY。测试接收端只允许预先指定的测试镜像。实际使用还要计算搜索、建链、人工确认和重启自检时间。

| 场景 | 蓝牙发送量 | 中位耗时 | 配置 |
|---|---:|---:|---|
| 小版本差分，备用槽已有相近内容 | 41,825 字节 | **2.116 秒** | DP02 通用版 |
| 高重复查找表，空白备用槽，独立整包 | 296,924 字节 | **4.865 秒** | XZ01 通用版 |
| 代码型整包，备用槽有旧内容 | 774,368 字节 | **10.264 秒** | XZ01 XMC-D |
| 高熵原包，不压缩 | 1,939,456 字节 | **23.972 秒** | RAW XMC-D |

代码型整包这三次中最快为 10.159 秒。高重复整包能跑进 5 秒，同一个包在已有代码的备用槽上单测是 6.894 秒。原包 12 秒和通常代码整包 5 秒的目标，在这套硬件上还没达到。不同硬件、镜像与起止点不能直接排名。

**整槽有多大？** 内嵌版每槽 1,984 KiB，1,894 KiB 用完仍余 90 KiB。另做了 [12 次真正的 1,984 KiB 满槽更新](bench/results/slot-limit.csv)和[连续 16 次 A/B 交替启动](bench/results/continuous.csv)，均核对首次启动确认。另有 [150 组纯链路测试](bench/results/radio.csv)。小差分通常直接连接更省时间，大包可尝试苹果端的 RV01 反向建链。

## 第一次用

1. 先按[安装手册](docs/installation.zh-CN.md)核对分区和板型，备份原 Flash。在匹配的空白 C3 开发板上有线装入一套固件。建议从 `embedded` 开始。
2. 内嵌版先正常上电，再按住 **BOOT / GPIO9 至少 1.2 秒**，松开后软复位进入 FBL。复位时不要一直按 BOOT。独立 FBL 请用下表方式。
3. 打开上位机，搜索 `FastOTA-C3`，确认设备标识。选择 `ota/` 里的完整应用 `.bin`，可附带 `.fxz` 整包压缩或与旧版匹配的 `.dp2` 差分包。选自动模式，开始更新。
4. 将板端控制台和可信上位机显示的 **16 位十六进制摘要** 逐位核对。一致后重新短按 GPIO9 确认。提交前可长按取消。
5. 等到 **READY** 后重启，或等 8 秒自动重启。确认新槽首次启动自检通过，控制台出现 **VALID**。

| 配置 | 单槽大小 | 适用情况 |
|---|---:|---|
| embedded | 1,984 KiB | 完整接收端，可通过软件接口或 BOOT 手势进入维护 |
| minimal | 1,984 KiB | 精简接收端，支持原包、zlib、DP01 和 DP02 |
| fbl | 1,792 KiB | 独立 384 KiB TEST 分区，业务应用不用带蓝牙栈。复位时将 GPIO3 拉低并在松开 RESET 后保持 2 秒，再释放 GPIO3 |

独立版与内嵌版的启动配置、分区和产品标识不同。独立版仍用 GPIO9 确认。不要把出厂合并包、引导程序、分区表或独立 FBL 本身当作 OTA 应用发送。

## 上位机

| 平台 | 使用方式 |
|---|---|
| [Windows / Linux](clients/desktop/README.md) | 解压后运行 Qt 界面或 `fastota-cli`，使用 Bleak |
| [macOS](clients/apple/README.md) | 原生 SwiftUI 应用 `FastOTA.app` 和 `fastota` 命令行 |
| [Android 8 及以上](clients/android/README.md) | 原生 Java 界面，可安装测试 APK 或自行编译 |
| [iOS 16 及以上](clients/apple/README.md) | 用 Xcode 选择开发团队并签名，再安装到手机 |

<p>
  <img src="docs/images/macos.png" width="39%" alt="macOS 原生界面">
  <img src="docs/images/desktop-simulation.png" width="41%" alt="桌面端离线模拟确认">
  <img src="docs/images/android-zh.png" width="17%" alt="安卓模拟器界面">
</p>

```sh
# 在发版机器上预先制包
python3 tools/compress.py --best new.bin
python3 tools/pack.py old.bin new.bin --format both

# Mac 命令行示例，UUID 取自扫描结果
./fastota --scan --timeout 15
./fastota --device UUID --bin new.bin --xz new.fxz --mode full --turbo --reboot
```

## 为什么能提速

- FT01 每包只占 1 字节序号，最多 64 包在途。无应答写配合累计确认和系统队列状态，卡住时回读进度，避免盲目重发。
- XZ01 用已写入且核验过的 Flash 保存长距离历史，C3 内存只保留热点数据。ZL01 使用片上 ROM 解码器。
- DP02 从正在运行的精确基线复制未变化的区域，只传重建指令和差异。仍支持 DP01。备用槽已有相同扇区时跳过重复擦写。
- 立即回读每次写入的数据，完成后独立复读整个镜像并验证 SHA-256、ESP 镜像结构和长度。业务应用须自行实现板级健康检查。

示例默认不要求配对。摘要可以查错，不能单独证明发布者身份。请使用可信固件，量产前按[接入手册](docs/installation.zh-CN.md)核实签名、安全启动和回滚策略。

## 许可

原创部分采用[自定义 MIT-NC 非商业许可](LICENSE)。源码公开，商业用途须另行获得许可。由于有非商业限制，它与标准 MIT 不同，也不符合 [OSI 开源定义](https://opensource.org/osd)。第三方代码保留[原有许可](NOTICE.md)。
