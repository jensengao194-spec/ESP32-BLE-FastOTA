// Optional RV01 tuning for a single Android FT01 full-image transfer.
// Only the NimBLE host owns the state. Radio negotiation never gates DATA.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { BULK_MIN_WIRE = 512 * 1024, BULK_TAIL = 32 * 1024, BULK_SHORT = 6 };
typedef struct {
    uint32_t epoch, sampled;
    int64_t check_at, timeout, sample_at;
    uint16_t expected;
    uint8_t step, retries;
    bool done, warmed, recovered;
} OtaBulk;

static inline bool bulk_warm_pending(const OtaBulk *b, uint32_t epoch) {
    return b->epoch != epoch || (!b->done && !b->warmed);
}
static inline bool bulk_eligible(bool selected, bool linked, bool fast, bool xz, uint32_t total,
                                 unsigned payload, unsigned rx_octets) {
    return selected && linked && fast && xz && total >= BULK_MIN_WIRE && payload >= 491 && rx_octets == 251;
}

// All intervals are in 1.25 ms units. A direct 6 -> 24 update left this
// controller pair with only ~3 writes per event. Confirm each change before
// requesting another one. A peer can keep its negotiated parameters.
static inline uint16_t bulk_next(OtaBulk *b, uint32_t epoch, int64_t now, uint16_t actual,
                                 uint32_t accepted, uint32_t remaining, bool draining, bool warming) {
    static const uint16_t steps[] = {12, 20, 26, 30};
    if (b->epoch != epoch || !b->expected)
        *b = (OtaBulk){.epoch = epoch, .expected = BULK_SHORT, .timeout = now + 1000000};
    if (b->done || now < b->check_at)
        return 0;
    if (actual != b->expected) {
        b->check_at = now + 10000;
        if (now >= b->timeout) {
            // An accepted HCI request may still finish with LL error 0x20.
            // Retry the second step once, only on the confirmed first interval.
            if (b->step == 2 && actual == steps[0] && !b->recovered) {
                b->recovered = true;
                b->step = 1;
                b->expected = actual;
            } else {
                b->done = true;
            }
        }
        return 0;
    }
    if (warming && b->step >= 2) {
        b->warmed = true;
        return 0;
    }
    if (!warming && remaining <= BULK_TAIL)
        return BULK_SHORT;
    if (b->step < sizeof steps / sizeof steps[0])
        return steps[b->step];
    // Check sustained throughput only with room for a complete flight.
    // Do not penalize the radio for backpressure from flash or the decoder.
    b->check_at = now + 50000;
    if (!accepted || draining) {
        b->sample_at = 0;
    } else if (!b->sample_at) {
        b->sample_at = now;
        b->sampled = accepted;
    } else if (now - b->sample_at >= 1000000) {
        uint32_t n = accepted - b->sampled;
        int64_t elapsed = now - b->sample_at;
        b->sample_at = now;
        b->sampled = accepted;
        if ((uint64_t)n * 1000 < (uint64_t)elapsed * 85)
            return BULK_SHORT;
    }
    return 0;
}

static inline void bulk_result(OtaBulk *b, int64_t now, uint16_t requested, bool success) {
    if (!success) {
        b->check_at = now + 50000;
        if ((b->recovered && b->step == 1) || ++b->retries >= 3)
            b->done = true;
        return;
    }
    b->retries = 0;
    b->done = requested == BULK_SHORT;
    b->expected = requested;
    b->step++;
    b->check_at = now + 12000;
    b->timeout = now + 1000000;
}
