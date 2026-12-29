#include "fastota_bulk.h"
#include <assert.h>
#include <stdio.h>

static uint16_t next(OtaBulk *s, int64_t now, uint16_t current) {
    return bulk_next(s, 1, now, current, 0, 1500000, false);
}
int main(void) {
    assert(bulk_eligible(true, true, true, true, 1550184, 491, 251));
    for (int i = 0; i < 7; ++i)
        assert(!bulk_eligible(i != 0, i != 1, i != 2, i != 3,
                              i == 4 ? 344788 : 1550184, i == 5 ? 240 : 491, i == 6 ? 27 : 251));
    OtaBulk b = {0};
    assert(next(&b, 1000, 6) == 12);
    bulk_result(&b, 1000, 12, true);
    assert(!next(&b, 25000, 6)); // No second request until the first actually took effect.
    assert(next(&b, 100000, 12) == 20);
    bulk_result(&b, 100000, 20, true);
    assert(next(&b, 300000, 20) == 26);
    bulk_result(&b, 300000, 26, true);
    assert(next(&b, 590000, 26) == 25);
    bulk_result(&b, 590000, 25, true);
    OtaBulk fast = b;
    assert(!bulk_next(&fast, 1, 900000, 25, 85000, 1200000, false));
    assert(!bulk_next(&fast, 1, 1900000, 25, 225000, 1060000, false));
    assert(bulk_next(&fast, 1, 2000000, 25, 1510000, 40000, false) == 6);
    bulk_result(&fast, 2000000, 6, true);
    assert(!next(&fast, 3000000, 6));
    assert(bulk_next(&fast, 2, 3000000, 6, 0, 1500000, false) == 12);
    assert(!bulk_next(&b, 1, 900000, 25, 85000, 1100000, false));
    assert(!bulk_next(&b, 1, 1950000, 25, 100000, 1085000, true));
    assert(!bulk_next(&b, 1, 2050000, 25, 110000, 1075000, false));
    assert(bulk_next(&b, 1, 3050000, 25, 165000, 1020000, false) == 6);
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
    puts("PASS large XZ link eligibility, negotiated steps, backpressure, retry limits and recovery");
}
