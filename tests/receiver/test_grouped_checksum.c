/* Exercise the exact application-side include without requiring ESP-IDF. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define CONFIG_IDF_TARGET_ESP32C3 1
#define CONFIG_FASTOTA_RV_BULK 1
#define MIN(a, b) ((a) < (b) ? (a) : (b))

struct segment {
    bool do_load;
    uint32_t *checksum;
    void *sha_handle;
};

static uint32_t input[16384 + 32], value, reference;
static size_t fed, length;

static void bootloader_sha256_data(void *ctx, const void *p, size_t bytes) {
    assert(ctx == &value && fed < length && p == &input[fed / 4]);
    assert(bytes == MIN(1024u, length - fed));
    /* IDF folds the group's first word immediately before the SHA call. */
    assert(value == (reference ^ input[fed / 4]));
    for (size_t i = 0; i < bytes / 4; ++i)
        reference ^= input[fed / 4 + i];
    fed += bytes;
}

static bool grouped(const struct segment *segment_data, const uint32_t *src, size_t data_len) {
#include "../../firmware/experiments/grouped-checksum/verify-body.inc"
    {
        /* This is where the unmodified SDK loop runs in a real build. */
        return false;
    }
    return true;
}

int main(void) {
    struct segment s = {false, &value, &value};
    uint32_t x = 17;
    for (size_t i = 0; i < sizeof input / sizeof *input; ++i)
        input[i] = x = x * 1664525u + 1013904223u;
    for (length = 0; length <= sizeof input; length += 4) {
        if (length > 8192 && length < 65536 - 128)
            continue;
        fed = 0;
        value = reference = 0x951322ef;
        assert(grouped(&s, input, length));
        assert(value == reference && fed == length);
    }
    assert(!grouped(&s, input, 1023));
    s.do_load = true;
    assert(!grouped(&s, input, 1024));
    s.do_load = false;
    s.checksum = NULL;
    assert(!grouped(&s, input, 1024));
    s.checksum = &value;
    s.sha_handle = NULL;
    assert(!grouped(&s, input, 1024));
    puts("PASS grouped XOR and SHA offsets, lengths, order and fallback");
}
