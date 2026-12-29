#pragma once
#include "fastota.h"

/* Example only. The product owns signal validity, allowed power modes, speed
 * thresholds, energy reserve and the interlock that persists across reset.
 * Return false if any required input is missing, inconsistent or invalid. */
struct vehicle_snapshot {
    int64_t oldest_age_us; /* age now, not the age at the last bus reception */
    bool stationary, mode_allowed, energy_ok, idle, fault_free;
};

struct vehicle_source {
    int64_t max_age_us;
    bool (*read)(enum fastota_checkpoint point, struct vehicle_snapshot *out);
};

static inline enum fastota_decision vehicle_guard(enum fastota_checkpoint point, void *context) {
    const struct vehicle_source *source = context;
    struct vehicle_snapshot s = {.oldest_age_us = -1};
    if (!source || !source->read || source->max_age_us <= 0 || !source->read(point, &s) ||
        s.oldest_age_us < 0 || s.oldest_age_us >= source->max_age_us)
        return FASTOTA_DENY_UNKNOWN;
    if (!s.stationary) return FASTOTA_DENY_MOTION;
    if (!s.mode_allowed) return FASTOTA_DENY_POWER_MODE;
    if (!s.energy_ok) return FASTOTA_DENY_POWER;
    if (!s.fault_free) return FASTOTA_DENY_FAULT;
    if (!s.idle) return FASTOTA_DENY_BUSY;
    return FASTOTA_ALLOW;
}
