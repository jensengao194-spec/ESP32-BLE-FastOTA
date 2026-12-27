#pragma once

#include "sdkconfig.h"
#include <stdbool.h>
#include <stdint.h>
#include "fastota_watchdog.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exclusive maintenance mode only. Call from one application task, after NVS
 * initialization and instead of starting the normal BLE transport. */
enum fastota_state {
    FASTOTA_IDLE = 0,
    FASTOTA_HEADER,
    FASTOTA_CONFIRM,
    FASTOTA_PREPARE,
    FASTOTA_RECEIVE,
    FASTOTA_VERIFY,
    FASTOTA_READY,
    FASTOTA_ERROR,
};

bool fastota_start(void);
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
// Optional normal-mode service. Only poll when the application can safely
// restart. Do not run alongside fastota_poll or another NimBLE owner.
bool fastota_start_listener(void);
void fastota_poll_listener(void);
#endif
void fastota_poll(void);
/* Pass the exact 32 bytes from the displayed CONFIRM snapshot to approve.
 * Take a fresh snapshot for each display update. */
void fastota_snapshot(uint8_t status[20], uint8_t digest[32]);
/* Local erase authorization only. Use the displayed digest from snapshot.
 * A valid active slot is mandatory. Approval is still required for DATA. */
bool fastota_preerase(const uint8_t digest[32]);
bool fastota_approve(const uint8_t digest[32]);
void fastota_cancel(void);

/* Embedded/minimal only. Call from a trusted application task with outputs
 * safe, after first-boot validation. Success restarts into the FBL and does
 * not return. A rejected request returns false without changing the boot
 * slot. This never approves an update. */
bool fastota_enter_fbl(void);

/* Consume once early on every boot, before starting other BLE users. Finish
 * the normal trial health checks before starting the maintenance loop.
 * Only the requesting slot may consume the request after a software reset. */
bool fastota_take_request(void);

/* Legacy entry point. Same checks as fastota_enter_fbl(), no error result. */
void fastota_request_restart(void);

#ifdef __cplusplus
}
#endif
