# ESP32-C3 · Grouped application checksum

仅限 ESP-IDF 6.0.2、已验证的 4 MiB XMC-D（JEDEC `46 40 16`）和配套引导程序。默认关闭。以下命令从仓库根目录构建常规版和分组校验预览版，后两行只打包和验证预览版。

```sh
python3 tools/build_firmware.py embedded --xmc-d --rv-bulk
python3 tools/build_firmware.py embedded --xmc-d --rv-bulk --grouped-checksum
python3 tools/package_firmware.py --rv-bulk --grouped-checksum
python3 tools/verify_firmware.py dist/FastOTA-C3-rv-bulk-xmc-d-grouped.zip
```

标准版位于 `build/rv-bulk-xmc-d/embedded`，预览版位于 `build/rv-bulk-xmc-d/grouped-checksum/embedded`。以上使用默认功率。只有已验证天线、供电和当地射频限制的设备才考虑 TX18。复现实测配置时给第二条命令加 `--rv-tx18`，给打包命令加 `--build-root build/tx18 --output dist/tx18`，并验证该目录下的压缩包。文件名相同，切勿混放。

实验只替换**应用构建目录**中的一个 IDF 编译单元。它把应用镜像的逐字 XOR 校验按 1024 字节分组，保留每个字、原 SHA 调用顺序、长度和指针，以及最终 IDF 选区。安装的 SDK 和引导程序均不修改。源文件校验值、目标或安全配置不匹配时停止构建，不能通过移除检查强行使用。生产环境维持默认设置。

台架上两次分组与前后两次对照相比，IDF 选区从均值 229.5 ms 降到 204.0 ms。同期整包均值为 10.809 s 和 10.712 s，分组版没有展示整包时间优势。复测时应分别记录数据段、排空、选区和 BEGIN 到 READY。弱信号或断连需要单独记录。

This option builds a separate application object for a pinned ESP-IDF 6.0.2 source file on a qualified XMC-D C3. It processes every checksum word and preserves the SDK's SHA update calls and final selection. It leaves the installed SDK, bootloader and default targets untouched. Unsupported builds stop at configuration. The commands above use default radio power. For the RF-qualified TX18 bench only, add `--rv-tx18` to the grouped build and `--build-root build/tx18 --output dist/tx18` to packaging. Verify the archive in that output directory. Compare both the SDK selection phase and the complete update using the same board and payload.
