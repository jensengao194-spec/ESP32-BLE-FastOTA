# 让设备决定何时升级 · OTA operating conditions

[English](#english) · [C API](../firmware/components/fastota/include/fastota.h) · [车况示例](../examples/conditions/vehicle_guard.h)

上位机可以发起请求，最终决定由设备本地作出。应用提供可信的状态快照。库不读取 CAN，不预设车速、电压、超时或 Power Mode 的具体值。未接入回调时，原有示例继续使用原来的鉴权和确认流程。

| 调用节点 | 返回拒绝时 |
|---|---|
| `FASTOTA_ENTER` 软件进入 FBL 前，包含 SG01 签名验过之后 | 应用继续运行，不写重启请求。处理原因后需重新请求 |
| `FASTOTA_INSTALL` 第一次准备备用槽前 | 不开始擦写。若单独授权过预擦，授权接收前会再检查一次，已经擦过的数据无法恢复 |
| `FASTOTA_ACTIVATE` 完成镜像检查和回读后、调用 IDF 选区前 | 不改变启动槽，已写的备用镜像不会自动启用。重新升级需要重新授权 |
| `FASTOTA_REBOOT` READY 后，即将执行软件重启时 | 保持 READY，约一秒后重查，允许后重启。此时已选新区，断电或外部复位仍可能进入新区 |

## 接入

1. 添加 [fastota 组件](../firmware/components/fastota)，按需复制 [vehicle_guard.h](../examples/conditions/vehicle_guard.h)。需要强制检查的产品在每个接收固件中启用 `CONFIG_FASTOTA_REQUIRE_GUARD=y`。漏注册时默认拒绝。RC5 源码包提供接口和示例，产品需接入本地信号并重新编译。
2. 应用实现下方的 `read_vehicle`。一次读取一份一致的本地快照，填入 `stationary`、`mode_allowed`、`energy_ok`、`idle`、`fault_free` 和最旧信号到当前的年龄 `oldest_age_us`。任一必需信号缺失、来源不可信、时间异常或总线失效时返回 false。复位后重新取值。供电预算覆盖升级和必要的恢复。
3. 在每次启动的控制任务里调用一次 `register_update_guard()`，包括 FBL 和恢复模式。在提交进入请求、启动监听或启动接收之前完成。注册失败时禁止升级并保持安全输出。回调只读本地快照，避免等总线、读文件、动态分配或重入 FastOTA。

```c
#include "vehicle_guard.h"

// Implement using the product's own signal cache. Never accept sender-supplied permission.
extern bool read_vehicle(enum fastota_checkpoint point, struct vehicle_snapshot *out);

static struct vehicle_source source = {
    .read = read_vehicle,
    .max_age_us = PRODUCT_OTA_MAX_AGE_US,  // define in the product configuration
};

bool register_update_guard(void) {
    return fastota_set_guard(vehicle_guard, &source);
}
```

没有车辆信号的产品可直接注册自己的 `fastota_guard_fn`，仅 `FASTOTA_ALLOW` 放行。拒绝码沿用 20 字节 Status 的错误字段。9 表示状态未知或过期，10 移动中，11 电源模式不允许，12 供电不足，13 忙，14 故障。软件入口返回 false，SG01 上位机可在原连接读取原因。READY 后推迟重启不改变已成功的选区结果。

## 升级中途撤销

车速、Power Mode 或供电可能在两个检查点之间变化。让本地监控任务在收到禁止事件时立即撤销本次许可。这样即使条件随后恢复，也不会继续这次刷写。接口只在事件发生时调用，不增加每包处理。

```c
// Called on the local monitor task, never from an ISR or from the sender.
void power_mode_lost(void) {
    uint32_t token = fastota_guard_token();
    if (token != 0)
        (void)fastota_revoke(token, FASTOTA_DENY_POWER_MODE);
}
```

- `token` 是本次启动内的本地编号，不是密钥。若应用使用事件队列，在检测到异常时获取编号，随事件传给处理任务。不要在消费旧事件时重新取号。编号为 0 表示没有可撤销的请求，过期编号不会影响下一次升级。即使没有活动请求，也应把最新状态更新到本地快照。
- 选区开始前撤销，设备报告对应错误，原启动槽不变。中断后重新发起并批准一次完整升级。进入 IDF 的同步选区操作后无法中途取消，撤销会锁住软件重启。即使上位机发送重启命令或原倒计时到期，也不会解除锁定。选区成功后仍显示 READY。
- **条件恢复后**，在 READY 状态由本地任务重新读取 `uint32_t hold = fastota_guard_token();`，核对条件并取得新的本地许可，再调用 `fastota_resume_reboot(hold)`。如果期间又有禁止事件，旧编号会失效。解除锁定后仍要通过 `FASTOTA_REBOOT` 检查。断电或外部复位不受这个软件锁控制。

## 运行边界

- **保留鉴权。** 使用已有可信业务通道时，先验证请求，再由应用任务停稳输出并调用 `fastota_enter_fbl()`。这只请求进入 FBL。普通流程仍需本地批准。另有 [SG01 签名直升](signed-entry.md)，通过 Python 工具发起，只授权这次镜像。SG01 和 RB01 极速配置仍分开构建，两者均可使用相同的检查回调。独立 TEST 引导和故障恢复可能直接进入 FBL，擦写与选区仍需通过检查。
- **保持联锁。** 应用要在允许进入后持续维持安全状态，覆盖复位、选区和首次启动。已开始的同步 Flash 操作不能中途撤销。普通用户取消仍用 `fastota_cancel()`，产品条件变化用 `fastota_revoke()`。
- **区分选区和启动。** 以 `FASTOTA_ACTIVATE` 作为最终放行点。一旦开始调用 `esp_ota_set_boot_partition()`，当前提交不可中断。保留新固件自检、未确认试启动回滚和连续五次看门狗复位的恢复流程。READY 不能证明新版本已经启动成功。

## English

Register `fastota_set_guard(fn, context)` once per boot on the controlling task, before software entry, the listener or receiver. Keep the context alive across all calls in this boot. Enable `CONFIG_FASTOTA_REQUIRE_GUARD=y` in **each** receiver build to refuse updates if registration is missing. With the option off, unmodified apps retain their previous behavior. Only `FASTOTA_ALLOW` permits an operation. See the [sample](../examples/conditions/vehicle_guard.h) and registration snippet above. Define the freshness limit and valid power modes in the product. Reject missing, untrusted or stale inputs and refresh them after reset.

The four checkpoints cover entry into the embedded loader, preparation before the first erase, activation before boot selection, and a software reboot after READY. An explicit early erase gets another check before reception. A refusal before selection preserves the current boot choice. A refusal after READY only delays software reset and retries after about one second. External reset or loss of power may already boot the selected image. Check first-boot health before marking it valid.

Read a local snapshot in the callback. Do not block, call FastOTA or wait for a bus. Keep outputs interlocked through reset. The guard does not grant write permission or replace authentication. Manual approval and the optional [signed entry](signed-entry.md) keep their existing authorization paths. See [status codes](protocol.md#product-conditions).

For an unsafe transition, capture `fastota_guard_token()` on a local monitor task when the event occurs and call `fastota_revoke(token, reason)` promptly. Keep updating the snapshot even if there is no active token. Never use an ISR or a network-supplied token. Old events cannot cancel a later transfer. Before selection, revocation ends the session. Once selection starts, a revocation holds software reset even after conditions improve. In READY, read a fresh token, make a new local release decision and call `fastota_resume_reboot(token)`. Another revocation invalidates that decision. The receiver still runs the reboot check. The number is local to one boot and conveys no authority to write. No per-packet callback or new ACK is required.

## 设计参考 · Design references

[UN R156 `7.2.2.1](https://eur-lex.europa.eu/eli/reg/2021/388/oj/eng/pdf#page=7) 涉及失败恢复、供电余量和安全状态。[AUTOSAR FOTA R25-11](https://www.autosar.org/fileadmin/standards/R25-11/CP/AUTOSAR_CP_RS_FirmwareOverTheAir.pdf#page=9) 的 RS_FOTA_00005、RS_FOTA_00013 分别涉及安全状态下激活和目标 ECU 触发回滚。这里借鉴这些原则，不声明车规合规或安全认证。These design references imply no certification.
