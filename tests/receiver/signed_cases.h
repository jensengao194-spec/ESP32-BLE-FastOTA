#pragma once
extern void simulate_restart(void);
static unsigned verified;
static uint8_t nonce;
void esp_fill_random(void *p, size_t n) { memset(p, ++nonce, n); }

// This fixture only models the result of PSA verification. The Python tests
// exercise actual P-256 signatures with a freshly generated key.
bool test_ticket_valid(const uint8_t *challenge, const uint8_t *hash, const uint8_t *sig) {
    ++verified;
    return challenge[0] == nonce && !memcmp(hash, digest, 32) && sig[0] == nonce && sig[63] == 42;
}

static int fragment(unsigned seq, uint8_t *ticket) {
    struct os_mbuf om = {.len = 17};
    om.data[0] = seq;
    memcpy(om.data + 1, ticket + seq * 16, 16);
    struct ble_gatt_access_ctxt ctx = {.op = BLE_GATT_ACCESS_OP_WRITE_CHR, .om = &om};
    in_callback = true;
    int rc = chars[10].access_cb(CONN, 0, &ctx, NULL);
    in_callback = false;
    return rc;
}

static void signed_case(const char *what) {
    entry_test = true;
    reset_reason = ESP_RST_SW;
    app_state = ESP_OTA_IMG_PENDING_VERIFY;
    assert(!fastota_start_listener());
    app_state = ESP_OTA_IMG_VALID;
    assert(fastota_start_listener());
    ble_hs_cfg.sync_cb();
    host_step(NULL);
    connect_peer();
    struct os_mbuf info = {0};
    assert(!access_chr(10, CONN, &info) && info.len == 20 && !memcmp(info.data, "SG01", 4));
    sha(image, 480, digest);
    assert(first_header(480));
    uint8_t ticket[96] = {0};
    memcpy(ticket, digest, 32);
    ticket[32] = info.data[4];
    ticket[95] = 42;
    if (!strcmp(what, "reorder")) {
        assert(fragment(1, ticket) && fragment(0, ticket));
        return;
    }
    if (!strcmp(what, "replay")) {
        disconnect();
        connect_peer();
    }
    if (!strcmp(what, "bad-signature")) ticket[95] ^= 1;
    for (unsigned i = 0; i < 6; ++i) {
        if (i == 2 && !strcmp(what, "timeout")) {
            clock_us += 5000000;
            assert(fragment(i, ticket));
            return;
        }
        assert(!fragment(i, ticket));
    }
    if (!strcmp(what, "disconnect")) disconnect();
    fastota_poll_listener();
    if (!strcmp(what, "guard-entry"))
        decision[FASTOTA_ENTER] = FASTOTA_DENY_MOTION;
    if (!strcmp(what, "revoke-entry"))
        assert(fastota_revoke(fastota_guard_token(), FASTOTA_DENY_MOTION));
    slow_entry = !strcmp(what, "slow-guard");
    if (!strcmp(what, "late-drop")) {
        disconnect();
        connect_peer();
    }
    if (!strcmp(what, "stale"))
        clock_us += 5000000;
    clock_us += 300001;
    fastota_poll_listener();
    assert(!begins && !selections);
    bool stale = !strcmp(what, "stale") || slow_entry;
    if (!strcmp(what, "guard-entry") || !strcmp(what, "revoke-entry") || stale) {
        check_status(FASTOTA_ERROR, stale ? 3 : FASTOTA_DENY_MOTION);
        assert(!fastota_guard_token());
        decision[FASTOTA_ENTER] = FASTOTA_ALLOW;
        fastota_poll_listener();
        assert(!restarts && !fastota_take_request());
        return;
    }
    if (!strcmp(what, "replay") || !strcmp(what, "disconnect") ||
        !strcmp(what, "bad-signature") || !strcmp(what, "late-drop")) {
        assert(!restarts && !checks[FASTOTA_ENTER] && !fastota_take_request());
        return;
    }
    assert(restarts == 1 && verified == 1);
    simulate_restart();
    if (strcmp(what, "guard-reset")) register_guard();
    if (!strcmp(what, "slot")) {
        running ^= 1;
        boot = running;
        assert(!fastota_take_request());
        return;
    }
    assert(fastota_take_request() && verified == 2);
    uint32_t grant_token = fastota_guard_token();
    assert(grant_token);
    assert(fastota_start());
    ble_hs_cfg.sync_cb();
    host_step(NULL);
    connect_peer();
    struct os_mbuf reply = {0};
    assert(!access_chr(10, CONN, &reply) && !memcmp(reply.data, "FB01", 4));
    assert(!memcmp(reply.data + 4, info.data + 4, 16));
    if (!strcmp(what, "revoke-grant")) {
        assert(fastota_revoke(grant_token, FASTOTA_DENY_POWER));
        check_status(FASTOTA_ERROR, FASTOTA_DENY_POWER);
        headers(480);
        assert(!begins && !erased && !selections);
        return;
    }
    if (!strcmp(what, "expired")) clock_us += 90000000;
    assert(!first_header(480));
    assert(grant_token == fastota_guard_token());
    if (!strcmp(what, "cancel-header")) {
        fastota_cancel();
        check_status(FASTOTA_ERROR, 3);
        headers(480); /* must need a physical press even for the same digest */
        assert(!begins && !erased && !selections && !fastota_revoke(grant_token, FASTOTA_DENY_FAULT));
        return;
    }
    struct os_mbuf second = {.len = 18, .data = {2}};
    memcpy(second.data + 1, digest + 15, 17);
    if (!strcmp(what, "wrong-image")) second.data[17] ^= 1;
    int rc = access_chr(CONTROL, CONN, &second);
    if (!strcmp(what, "guard-install") || !strcmp(what, "guard-reset")) {
        assert(!rc);
        decision[FASTOTA_INSTALL] = FASTOTA_DENY_POWER;
        fastota_poll();
        check_status(FASTOTA_ERROR, !strcmp(what, "guard-reset") ? FASTOTA_DENY_UNKNOWN : FASTOTA_DENY_POWER);
        assert(!begins && !erased && !selections && boot == running);
        headers(480); /* refusal also consumes this grant */
    } else if (!strcmp(what, "valid")) {
        assert(!rc);
        check_status(FASTOTA_PREPARE, 0);
        fastota_poll();
        check_status(FASTOTA_RECEIVE, 0);
        assert(!packet(0, image, 240) && !packet(240, image + 240, 240));
        fastota_poll();
        assert(!command(3));
        fastota_poll();
        check_status(FASTOTA_READY, 0);
        assert(selections == 1 && boot != running && !memcmp(flash, image, 480));
    } else {
        assert(rc && !begins && !selections);
        headers(480); // failed grant cannot be reused, requires a local press
        assert(!begins);
    }
}
