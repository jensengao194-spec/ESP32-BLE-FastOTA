// Internal to fastota.c. The application task owns verification and restart.
// BLE callbacks only assemble a bounded request for their current connection.
#pragma once
#ifndef FASTOTA_HOST_TEST
#include "esp_random.h"
#endif

typedef struct {
    uint8_t challenge[16], digest[32], signature[64];
} EntryTicket;
_Static_assert(sizeof(EntryTicket) == 112, "SG01 wire layout");

static RTC_NOINIT_ATTR EntryTicket saved_ticket;
static EntryTicket pending_ticket, grant;
static bool listening, grant_active;
static int64_t grant_deadline, frame_deadline;
static unsigned collected;
static const ble_uuid128_t entry_uuid = OTA_UUID(16);

#ifndef FASTOTA_HOST_TEST
static bool ticket_valid(const EntryTicket *ticket) {
    static const char hex[] = CONFIG_FASTOTA_SIGNER_HEX;
    _Static_assert(sizeof hex == 131, "Provide an uncompressed P-256 public key as 130 hex digits");
    uint8_t point[65] = {0};
    for (unsigned i = 0; i < 130; ++i) {
        unsigned c = hex[i];
        if (c >= '0' && c <= '9') c -= '0';
        else if (c >= 'a' && c <= 'f') c -= 'a' - 10;
        else return false;
        point[i / 2] = (point[i / 2] << 4) | c;
    }
    if (point[0] != 4 || psa_crypto_init() != PSA_SUCCESS)
        return false;
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attrs, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attrs, 256);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_algorithm_t alg = PSA_ALG_ECDSA(PSA_ALG_SHA_256);
    psa_set_key_algorithm(&attrs, alg);
    mbedtls_svc_key_id_t key;
    psa_status_t rc = psa_import_key(&attrs, point, sizeof point, &key);
    psa_reset_key_attributes(&attrs);
    if (rc != PSA_SUCCESS)
        return false;
    uint8_t message[52] = {'S','G','0','1'};
    memcpy(message + 4, ticket->challenge, 16);
    memcpy(message + 20, ticket->digest, 32);
    rc = psa_verify_message(key, alg, message, sizeof message, ticket->signature, 64);
    psa_destroy_key(key);
    return rc == PSA_SUCCESS;
}
#else
extern bool test_ticket_valid(const uint8_t *, const uint8_t *, const uint8_t *);
static bool ticket_valid(const EntryTicket *t) {
    return test_ticket_valid(t->challenge, t->digest, t->signature);
}
#endif

static int entry_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)attr;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t value[20] = {0};
        portENTER_CRITICAL(&mux);
        if (listening) {
            memcpy(value, "SG01", 4);
            memcpy(value + 4, pending_ticket.challenge, 16);
        } else if (grant_active) {
            memcpy(value, "FB01", 4);
            memcpy(value + 4, grant.challenge, 16);
        }
        portEXIT_CRITICAL(&mux);
        return os_mbuf_append(ctxt->om, value, sizeof value) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    uint8_t frame[17];
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR || !ctxt->om ||
        OS_MBUF_PKTLEN(ctxt->om) != sizeof frame || os_mbuf_copydata(ctxt->om, 0, sizeof frame, frame))
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    bool ok = listening && conn == s.conn && conn != BLE_HS_CONN_HANDLE_NONE &&
              collected < 6 && frame[0] == collected && (!collected || now < frame_deadline);
    if (ok) {
        if (!collected) frame_deadline = now + 5000000;
        memcpy((uint8_t *)&pending_ticket + 16 + 16 * collected++, frame + 1, 16);
    } else if (listening && conn == s.conn) {
        collected = 7; // reconnect to request a fresh challenge
    }
    portEXIT_CRITICAL(&mux);
    return ok ? 0 : BLE_ATT_ERR_WRITE_NOT_PERMITTED;
}
