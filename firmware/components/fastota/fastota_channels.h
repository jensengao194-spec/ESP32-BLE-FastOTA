// LE Host Channel Classification is controller-wide. This component is the
// sole connection owner. No class change is allowed on the active OTA ACL.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

enum { RF_ALL, RF_MIDDLE, RF_LOW, RF_HIGH, RF_COUNT, RF_UNKNOWN = 255 };
typedef struct {
    uint8_t peer[5], requested;
    bool observed, selected, restricted;
    int64_t refresh, command;
} OtaRadio;

// BF01 peers can opt into the first two interval requests during preflight.
// Both request forms use the same profile ids and readback format.
static inline uint8_t ota_hint(uint8_t byte) {
    if ((byte & 0xf0) != 0xa0 && (byte & 0xf0) != 0xb0) return RF_UNKNOWN;
    return (byte & 15) < RF_COUNT ? byte & 15 : RF_UNKNOWN;
}
static inline unsigned ota_channel_count(const uint8_t map[5]) {
    unsigned count = 0;
    if (map[4] & 0xe0) return 0;
    for (unsigned i = 0; i < 37; i++)
        count += (map[i / 8] >> (i % 8)) & 1;
    return count;
}
static inline void ota_map(uint8_t profile, uint8_t map[5]) {
    static const uint8_t first[] = {0, 12, 0, 20};
    map[0] = map[1] = map[2] = map[3] = 0xff;
    map[4] = 0x1f;
    if (profile && profile < RF_COUNT)
        for (unsigned i = first[profile]; i < first[profile] + 17u; i++)
            map[i / 8] &= (uint8_t)~(1u << (i % 8));
}
static inline uint8_t ota_profile(const uint8_t map[5]) {
    uint8_t expected[5];
    for (uint8_t i = 0; i < RF_COUNT; i++) {
        ota_map(i, expected);
        if (!memcmp(map, expected, 5)) return i;
    }
    return RF_UNKNOWN;
}
// Sampling during the initial phone-central link adds no ATT traffic.
// A fresh peer classification takes precedence over historical rates.
static inline void ota_observe(OtaRadio *r, int64_t now, uint16_t conn,
                               int (*read_map)(uint16_t, uint8_t *)) {
    if (now < r->refresh) return;
    r->refresh = now + 400000;
    uint8_t map[5];
    if (read_map(conn, map)) return;
    unsigned n = ota_channel_count(map);
    r->observed = n > 0 && n < 37;
    if (r->observed) memcpy(r->peer, map, 5);
}
// Only issue the hint before connecting as central. Some controllers take
// the intersection of successive requests for the life of an existing ACL.
static inline void ota_preselect(OtaRadio *r, int64_t now, int (*send)(const uint8_t *)) {
    if (r->selected) return;
    r->selected = true;
    if (r->restricted || now < r->command) return;
    uint8_t map[5];
    if (r->observed) {
        if (ota_channel_count(r->peer) < 20) return;
        memcpy(map, r->peer, 5);
    } else {
        if (!r->requested || r->requested >= RF_COUNT) return;
        ota_map(r->requested, map);
    }
    r->command = now + 1000000;
    r->restricted = !send(map);
}
static inline void ota_release(OtaRadio *r, int64_t now, int (*send)(const uint8_t *)) {
    r->selected = false;
    r->requested = RF_ALL;
    if (!r->restricted || now < r->command) return;
    uint8_t map[5];
    ota_map(RF_ALL, map);
    r->command = now + 1000000;
    if (!send(map)) r->restricted = false;
}
