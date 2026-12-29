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

/* Product policy, independent of authentication and local approval. Invoked
 * on the owner task, never under the BLE lock or for individual DATA writes.
 * Read a coherent, fresh local snapshot. Do not block or call FastOTA here. */
enum fastota_checkpoint {
    FASTOTA_ENTER,      /* before restarting into the embedded loader */
    FASTOTA_INSTALL,    /* before preparing the inactive slot, including pre-erase */
    FASTOTA_ACTIVATE,   /* after verification, before changing the boot slot */
    FASTOTA_REBOOT,     /* READY, boot slot already selected, before software reset */
};

enum fastota_decision {
    FASTOTA_ALLOW = 1,  /* the only positive decision */
    FASTOTA_DENY_UNKNOWN = 9,  /* missing, invalid or stale inputs */
    FASTOTA_DENY_MOTION = 10,
    FASTOTA_DENY_POWER_MODE = 11,
    FASTOTA_DENY_POWER = 12,
    FASTOTA_DENY_BUSY = 13,
    FASTOTA_DENY_FAULT = 14,
};

typedef enum fastota_decision (*fastota_guard_fn)(enum fastota_checkpoint point, void *context);

/* Register once per boot before any FastOTA service or entry request. The
 * context must outlive the service. CONFIG_FASTOTA_REQUIRE_GUARD makes a
 * missing callback deny by default, including after a software reset. */
bool fastota_set_guard(fastota_guard_fn guard, void *context);

/* Local event interlock. A monitor task may call these concurrently with
 * the owner. Never call from an ISR. Capture the token when a condition
 * fails, before queuing an event. Zero means no active request. Tokens are
 * opaque, valid only in this boot and must never come from a sender. */
uint32_t fastota_guard_token(void);
/* Report a FASTOTA_DENY_* reason. Before selection this ends the request.
 * Once selection starts it holds software reboot instead. Returns false
 * for a stale token or once a software reset has been committed. */
bool fastota_revoke(uint32_t token, enum fastota_decision reason);
/* Local release only after fresh approval in READY. Read a new token for
 * this decision. Another revocation invalidates it. The owner still checks
 * FASTOTA_REBOOT before reset. This function never initiates a reset. */
bool fastota_resume_reboot(uint32_t token);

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
