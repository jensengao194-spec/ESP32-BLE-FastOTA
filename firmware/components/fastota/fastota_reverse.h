// Included by fastota.c. Every field here is owned by the NimBLE host task.
// RV01 reverses the link role only. The board is still the GATT server and
// OTA still requires a separate, fresh local confirmation of the exact digest.
#pragma once
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
#include "host/ble_hs_hci.h"
#ifdef CONFIG_FASTOTA_RV_TX18
#include "esp_bt.h"
#endif
#include "fastota_channels.h"
static OtaRadio radio;
#endif
static const ble_uuid128_t reverse_uuid = OTA_UUID(12), wake_uuid = OTA_UUID(13);
static struct {
    enum { NORMAL, HANDOFF, SEARCH, CONNECTING, DISCOVER, LINKED, CLOSING } phase;
    ble_uuid128_t token;
    bool short_interval;
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    bool report_map, warm_intervals;
#endif
    uint16_t conn, first, last, value, cccd;
    int64_t after, deadline;
} rv;

static int reverse_request(const uint8_t *p, uint16_t n, int64_t now) {
    bool short_interval = false;
#ifdef CONFIG_FASTOTA_RV_BULK
    short_interval = n == 18 && p[17] == 6;
#endif
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    uint8_t profile = n == 19 && p[17] == 6 ? ota_hint(p[18]) : RF_UNKNOWN;
    bool hint = profile != RF_UNKNOWN;
    short_interval |= hint;
#endif
    if ((n != 17 && !short_interval) || s.state != FASTOTA_IDLE || rv.phase != NORMAL)
        return ERR_PROTOCOL;
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    rv.report_map = hint;
    rv.warm_intervals = hint && (p[18] & 0xf0) == 0xb0;
    radio.requested = hint ? profile : RF_ALL;
#endif
    rv.short_interval = short_interval;
    rv.token.u.type = BLE_UUID_TYPE_128;
    for (unsigned i = 0; i < 16; ++i)
        rv.token.value[i] = p[16 - i]; // UUID on the wire is network order
    rv.phase = HANDOFF;
    rv.conn = s.conn;
    rv.after = now + 200000;
    rv.deadline = now + 12000000;
    return 0;
}
static void reverse_close(void) {
    rv.phase = CLOSING;
    if (ble_gap_terminate(rv.conn, BLE_ERR_REM_USER_CONN_TERM))
        rv.phase = NORMAL;
}
static int rv_subscribed(uint16_t h, const struct ble_gatt_error *err, struct ble_gatt_attr *a, void *arg) {
    if (h == rv.conn && rv.phase == DISCOVER) {
        if (err->status)
            reverse_close();
        else {
            rv.phase = LINKED;
#ifdef CONFIG_FASTOTA_RV_TX18
            // Best effort on this ACL only. Continue at the current power on failure.
            if (rv.warm_intervals)
                (void)esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, h, ESP_PWR_LVL_P18);
#endif
        }
    }
    return 0;
}
static int rv_descriptor(uint16_t h, const struct ble_gatt_error *err, uint16_t value,
                         const struct ble_gatt_dsc *d, void *arg) {
    if (h != rv.conn || rv.phase != DISCOVER)
        return 0;
    if (!err->status) {
        if (!ble_uuid_cmp(&d->uuid.u, BLE_UUID16_DECLARE(0x2902)))
            rv.cccd = d->handle;
    } else {
        const uint8_t enable[] = {1, 0};
        if (err->status != BLE_HS_EDONE || !rv.cccd ||
            ble_gattc_write_flat(h, rv.cccd, enable, sizeof enable, rv_subscribed, NULL))
            reverse_close();
    }
    return 0;
}
static int rv_characteristic(uint16_t h, const struct ble_gatt_error *err,
                             const struct ble_gatt_chr *c, void *arg) {
    if (h != rv.conn || rv.phase != DISCOVER)
        return 0;
    if (!err->status) {
        if (!ble_uuid_cmp(&c->uuid.u, &wake_uuid.u) && (c->properties & BLE_GATT_CHR_PROP_NOTIFY))
            rv.value = c->val_handle;
    } else if (err->status != BLE_HS_EDONE || !rv.value || rv.value >= rv.last ||
               ble_gattc_disc_all_dscs(h, rv.value, rv.last, rv_descriptor, NULL))
        reverse_close();
    return 0;
}
static int rv_service(uint16_t h, const struct ble_gatt_error *err,
                      const struct ble_gatt_svc *svc, void *arg) {
    if (h != rv.conn || rv.phase != DISCOVER)
        return 0;
    if (!err->status) {
        rv.first = svc->start_handle;
        rv.last = svc->end_handle;
    } else if (err->status != BLE_HS_EDONE || !rv.first ||
               ble_gattc_disc_all_chrs(h, rv.first, rv.last, rv_characteristic, NULL))
        reverse_close();
    return 0;
}
static int rv_mtu(uint16_t h, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
    if (h == rv.conn && rv.phase == DISCOVER &&
        ble_gattc_disc_svc_by_uuid(h, &rv.token.u, rv_service, NULL))
        reverse_close();
    return 0;
}
static void reverse_event(struct ble_gap_event *event) {
    switch (event->type) {
    case BLE_GAP_EVENT_DISCONNECT:
        if (rv.conn == event->disconnect.conn.conn_handle) {
            rv.phase = rv.phase == HANDOFF ? SEARCH : NORMAL;
            rv.conn = BLE_HS_CONN_HANDLE_NONE;
        }
        break;
    case BLE_GAP_EVENT_DISC: {
        if (rv.phase != SEARCH)
            break;
        struct ble_hs_adv_fields fields;
        if (ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data))
            break;
        for (unsigned i = 0; i < fields.num_uuids128; ++i) {
            if (ble_uuid_cmp(&fields.uuids128[i].u, &rv.token.u))
                continue;
            if (ble_gap_disc_cancel())
                break;
            // 8.75 ms for existing senders, 7.5 ms only by RB01 request.
            unsigned interval = rv.short_interval ? 6 : 7;
            const struct ble_gap_conn_params params = {
                .scan_itvl = 32, .scan_window = 32, .itvl_min = interval, .itvl_max = interval,
                .supervision_timeout = 400, .min_ce_len = 2 * interval, .max_ce_len = 2 * interval};
            rv.phase = CONNECTING;
            if (ble_gap_connect(addr_type, &event->disc.addr, 3000, &params, gap_event, NULL))
                rv.phase = SEARCH;
            break;
        }
        break;
    }
    case BLE_GAP_EVENT_CONNECT:
        if (rv.phase == CONNECTING) {
            if (event->connect.status) {
                rv.phase = SEARCH;
                break;
            }
            rv.conn = event->connect.conn_handle;
            rv.phase = DISCOVER;
            rv.first = rv.last = rv.value = rv.cccd = 0;
            (void)ble_gap_set_data_len(rv.conn, 251, 2120);
            (void)ble_gap_set_prefered_le_phy(rv.conn, 2, 2, 0);
            if (ble_gattc_exchange_mtu(rv.conn, rv_mtu, NULL))
                rv_mtu(rv.conn, NULL, 0, NULL);
        }
        break;
    default:
        break;
    }
}
static bool reverse_active(int64_t now) {
    if (rv.phase == NORMAL) {
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
        ota_release(&radio, now, ble_hs_hci_set_chan_class);
#endif
        return false;
    }
    if (rv.phase == LINKED || rv.phase == CLOSING)
        return true;
    if (now >= rv.deadline) {
        if (rv.phase == SEARCH)
            (void)ble_gap_disc_cancel();
        else if (rv.phase == CONNECTING)
            (void)ble_gap_conn_cancel();
        else {
            reverse_close();
            return true;
        }
        rv.phase = NORMAL;
        return false;
    }
    if (rv.phase == HANDOFF && now >= rv.after) {
        rv.after = rv.deadline;
        if (ble_gap_terminate(rv.conn, BLE_ERR_REM_USER_CONN_TERM))
            rv.phase = NORMAL;
    } else if (rv.phase == SEARCH && !ble_gap_disc_active()) {
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
        if (rv.short_interval)
            ota_preselect(&radio, now, ble_hs_hci_set_chan_class);
#endif
        const struct ble_gap_disc_params scan = {.itvl = 64, .window = 60};
        if (ble_gap_disc(addr_type, 1500, &scan, gap_event, NULL))
            rv.phase = NORMAL;
    }
    return rv.phase != NORMAL;
}
