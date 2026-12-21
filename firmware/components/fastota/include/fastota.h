#pragma once

#include <stdbool.h>
#include <stdint.h>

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
void fastota_poll(void);
/* Pass the exact 32 bytes from the displayed CONFIRM snapshot to approve.
 * Take a fresh snapshot for each display update. */
void fastota_snapshot(uint8_t status[20], uint8_t digest[32]);
bool fastota_approve(const uint8_t digest[32]);
void fastota_cancel(void);

/* A one-shot software request. Check it at startup after handling any
 * pending first-boot self-test. No NVS writes and no new partition. */
void fastota_request_restart(void);
bool fastota_take_request(void);
