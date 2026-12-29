#include "fastota_channels.h"
#include "fastota_bulk.h"
#include <assert.h>
#include <stdio.h>

static uint16_t next(OtaBulk *s, int64_t now, uint16_t current) {
    return bulk_next(s, 1, now, current, 0, 1500000, false, false);
}
static uint8_t map_now[5];
static unsigned reads, writes;
static bool reject;
static int set_map(const uint8_t *map) {
    ++writes;
    if (reject) return 1;
    memcpy(map_now, map, 5);
    return 0;
}
static int get_map(uint16_t conn, uint8_t *map) {
    assert(conn == 7);
    ++reads;
    if (reject) return 1;
    memcpy(map, map_now, 5);
    return 0;
}
static void test_channels(void) {
    for (unsigned i = 0; i < RF_COUNT; ++i) {
        ota_map(i, map_now);
        assert(ota_profile(map_now) == i);
        assert(ota_channel_count(map_now) == (i ? 20u : 37u));
    }
    ota_map(RF_MIDDLE, map_now);
    assert(!memcmp(map_now, (uint8_t[]){255,15,0,224,31}, 5));
    OtaRadio r = {.requested = RF_HIGH};
    ota_observe(&r, 1, 7, get_map);
    ota_observe(&r, 399999, 7, get_map);
    assert(r.observed && reads == 1);
    ota_preselect(&r, 500000, set_map);
    assert(writes == 1 && r.restricted && ota_profile(map_now) == RF_MIDDLE);
    ota_preselect(&r, 1600000, set_map);
    assert(writes == 1);
    reject = true;
    ota_release(&r, 1800000, set_map);
    assert(r.restricted && writes == 2);
    reject = false;
    ota_release(&r, 2000000, set_map);
    assert(r.restricted && writes == 2);
    ota_release(&r, 2800000, set_map);
    assert(!r.restricted && writes == 3 && ota_profile(map_now) == RF_ALL);
    r = (OtaRadio){.requested = RF_HIGH};
    ota_observe(&r, 1, 7, get_map);
    ota_preselect(&r, 500000, set_map);
    assert(writes == 4 && ota_profile(map_now) == RF_HIGH);
    ota_release(&r, 520000, set_map);
    assert(r.restricted && writes == 4);
    ota_release(&r, 1600000, set_map);
    assert(!r.restricted && writes == 5);
    r = (OtaRadio){.requested = RF_MIDDLE};
    memset(map_now, 0, 5);
    map_now[0] = 7;
    ota_observe(&r, 1, 7, get_map);
    ota_preselect(&r, 500000, set_map);
    assert(r.observed && writes == 5 && !r.restricted);
    map_now[4] = 0x80;
    assert(!ota_channel_count(map_now) && ota_profile(map_now) == RF_UNKNOWN);
    r = (OtaRadio){.requested = RF_MIDDLE};
    reject = true;
    ota_preselect(&r, 500000, set_map);
    ota_preselect(&r, 1800000, set_map);
    assert(!r.restricted && writes == 6);
    puts("PASS preflight classification, peer preference, no live reclassification and reset");
}

int main(void) {
    test_channels();
    for (unsigned i = 0; i < 256; ++i) {
        bool valid = (i >= 0xa0 && i <= 0xa3) || (i >= 0xb0 && i <= 0xb3);
        assert(ota_hint(i) == (valid ? i & 15 : RF_UNKNOWN));
    }
    assert(bulk_eligible(true, true, true, true, 1550184, 491, 251));
    for (int i = 0; i < 7; ++i)
        assert(!bulk_eligible(i != 0, i != 1, i != 2, i != 3,
                              i == 4 ? 344788 : 1550184, i == 5 ? 240 : 491, i == 6 ? 27 : 251));
    OtaBulk b = {0};
    assert(bulk_warm_pending(&b, 1));
    assert(next(&b, 1000, 6) == 12);
    bulk_result(&b, 1000, 12, true);
    assert(!next(&b, 25000, 6)); // No second request until the first actually took effect.
    assert(bulk_warm_pending(&b, 1));
    assert(next(&b, 100000, 12) == 20);
    bulk_result(&b, 100000, 20, true);
    assert(bulk_warm_pending(&b, 1)); // queued, not yet negotiated
    assert(!bulk_next(&b, 1, 280000, 20, 0, 0, false, true));
    assert(!bulk_warm_pending(&b, 1) && bulk_warm_pending(&b, 2));
    assert(next(&b, 300000, 20) == 26);
    bulk_result(&b, 300000, 26, true);
    assert(next(&b, 590000, 26) == 30);
    bulk_result(&b, 590000, 30, true);
    OtaBulk fast = b;
    assert(!bulk_next(&fast, 1, 900000, 30, 85000, 1200000, false, false));
    assert(!bulk_next(&fast, 1, 1900000, 30, 225000, 1060000, false, false));
    assert(!bulk_next(&fast, 1, 1950000, 30, 1510000, BULK_TAIL + 1, false, false));
    assert(bulk_next(&fast, 1, 2000000, 30, 1520000, BULK_TAIL, false, false) == 6);
    bulk_result(&fast, 2000000, 6, true);
    assert(!next(&fast, 3000000, 6));
    assert(bulk_next(&fast, 2, 3000000, 6, 0, 1500000, false, false) == 12);
    assert(!bulk_next(&b, 1, 900000, 30, 85000, 1100000, false, false));
    assert(!bulk_next(&b, 1, 1950000, 30, 100000, 1085000, true, false));
    assert(!bulk_next(&b, 1, 2050000, 30, 110000, 1075000, false, false));
    assert(bulk_next(&b, 1, 3050000, 30, 165000, 1020000, false, false) == 6);
    b = (OtaBulk){0};
    for (int i = 0; i < 3; ++i) {
        int64_t t = 50000LL * i;
        assert(next(&b, t, 6) == 12);
        bulk_result(&b, t, 12, false);
        assert(!next(&b, t + 5000, 6));
    }
    assert(!next(&b, 300000, 6));
    b = (OtaBulk){0};
    assert(next(&b, 1, 6) == 12);
    bulk_result(&b, 1, 12, true);
    assert(!next(&b, 1100000, 6) && b.done);
    // If the second request never took effect, restart only that step.
    b = (OtaBulk){0};
    assert(bulk_next(&b, 2, 0, 6, 0, 0, false, true) == 12);
    bulk_result(&b, 0, 12, true);
    assert(bulk_next(&b, 2, 180000, 12, 0, 0, false, true) == 20);
    bulk_result(&b, 180000, 20, true);
    OtaBulk unexpected = b;
    assert(!bulk_next(&unexpected, 2, 1180000, 24, 0, 0, false, true));
    assert(unexpected.done && !unexpected.recovered);
    assert(!bulk_next(&b, 2, 1180000, 12, 0, 0, false, true));
    assert(b.recovered && !b.done && b.step == 1);
    assert(bulk_next(&b, 2, 1190000, 12, 0, 0, false, true) == 20);
    OtaBulk rejected = b;
    bulk_result(&rejected, 1190000, 20, false);
    assert(rejected.done);
    bulk_result(&b, 1190000, 20, true);
    OtaBulk recovered = b;
    assert(!bulk_next(&b, 2, 2200000, 12, 0, 0, false, true) && b.done);
    assert(!bulk_next(&recovered, 2, 1400000, 20, 0, 0, false, true) && recovered.warmed);
    assert(bulk_next(&recovered, 2, 1450000, 20, 4096, 900000, false, false) == 26);
    puts("PASS confirmed preflight, bounded interval recovery and peer refusal");
    puts("PASS large XZ link eligibility, negotiated steps, backpressure, retry limits and recovery");
}
