// Link the real state machine with the platform test doubles. Model a reset
// by retaining only the request and ticket. No production test hook is exposed.
#include "../../firmware/components/fastota/fastota.c"

void simulate_restart(void) {
    assert(listening && !writer.open);
    free(ring);
    ring = NULL;
    product_guard = NULL;
    guard_context = NULL;
    listening = false;
    synced = false;
    memset(&s, 0, sizeof s);
    s.conn = BLE_HS_CONN_HANDLE_NONE;
    collected = 0;
    memset(&pending_ticket, 0, sizeof pending_ticket);
}
