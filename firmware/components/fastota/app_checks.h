#pragma once
#include <stdbool.h>
#include <stdint.h>

// ESP-IDF stores up to 31 printable ASCII bytes followed by NUL.
static inline bool fastota_version_valid(const char *version) {
    for (unsigned i = 0; i < 32; ++i) {
        unsigned char c = version[i];
        if (!c) return i > 0;
        if (c < 0x20 || c > 0x7e) return false;
    }
    return false;
}
