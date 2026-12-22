#pragma once

#include <stdbool.h>
#include <stdint.h>

// The demo console accepts a whole lowercase line. A bad byte invalidates
// the rest of that line, including a valid-looking suffix on a long input.
static inline bool fbl_command_byte(uint8_t *matched, uint8_t ch) {
    if (ch == '\r' || ch == '\n') {
        bool complete = *matched == 3;
        *matched = 0;
        return complete;
    }
    *matched = *matched < 3 && ch == "fbl"[*matched] ? *matched + 1 : 4;
    return false;
}
