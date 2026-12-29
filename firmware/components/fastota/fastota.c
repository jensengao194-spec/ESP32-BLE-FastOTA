#include "fastota.h"
#include "app_checks.h"
#include "sdkconfig.h"

#include <stdlib.h>
#include <string.h>

#ifdef FASTOTA_HOST_TEST
#include "ota_fixture.h"
#else
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_image_format.h"
#ifdef CONFIG_FASTOTA_RV_BULK
#include "esp_cpu.h"
#include "esp_flash.h"
#endif
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/hci_common.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "psa/crypto.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#endif

#include "fastota_inflate.h"
#define OTA_UUID(n) BLE_UUID128_INIT(0x5d, 0xb4, 0x32, 0x76, 0x52, 0x6c, 0xf4, 0xb1, 0x46, 0x4d, 0xdc, 0x29, n, 0x00, 0xb1, 0xfb)
_Static_assert(sizeof(CONFIG_FASTOTA_NAME) <= 30, "scan response name too long");
static const char *product;
#ifdef CONFIG_FASTOTA_XZ
static const ble_uuid128_t xz_uuid = OTA_UUID(14), prepare_uuid = OTA_UUID(15);
#endif
static const ble_uuid128_t service_uuid = OTA_UUID(1), control_uuid = OTA_UUID(2),
                           data_uuid = OTA_UUID(3), status_uuid = OTA_UUID(4), codec_uuid = OTA_UUID(5),
                           base_uuid = OTA_UUID(6), fast_uuid = OTA_UUID(9),
                           copy_uuid = OTA_UUID(10), product_uuid = OTA_UUID(11);
enum {
    LEGACY_WINDOW = 32,
    WINDOW = 64,
    MTU = CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU >= 498 ? 498 : 247,
    PAYLOAD = MTU - 7,
    BLOCK = 4096,
    RING = MTU > 247 ? 8 * BLOCK : 4 * BLOCK,
    MIN_IMAGE = 32 + 256, /* image and segment headers plus the ESP app descriptor */
    HEADER_BYTES = 112,
};
_Static_assert(WINDOW * (PAYLOAD + 3) <= RING, "receive window must fit in the ring");

enum {
    ERR_PROTOCOL = 1,
    ERR_LENGTH,
    ERR_CANCEL,
    ERR_FLASH,
    ERR_SHA,
    ERR_IMAGE,
    ERR_RESOURCE,
    ERR_BOOT,
};

/* Only poll owns the IDF OTA handle. The host appends to the ring, poll reads
 * up to the accepted offset, then releases space only after consuming data.
 * A new session cannot enter RECEIVE until poll has retired the old handle. */
static const esp_partition_t *target, *base;
static uint32_t base_size;
static uint8_t identity[36] = {'D', 'P', '0', '1'};
static uint8_t *ring;
static fastota_guard_fn product_guard;
static void *guard_context;

bool fastota_set_guard(fastota_guard_fn guard, void *context) {
    if (!guard || product_guard || ring || xPortInIsrContext())
        return false;
    guard_context = context;
    product_guard = guard;
    return true;
}

static uint8_t denial_code(enum fastota_decision decision) {
    return decision >= FASTOTA_DENY_UNKNOWN && decision <= FASTOTA_DENY_FAULT
               ? (uint8_t)decision : FASTOTA_DENY_UNKNOWN;
}

static uint8_t guard_error(enum fastota_checkpoint point) {
    if (!product_guard) {
#ifdef CONFIG_FASTOTA_REQUIRE_GUARD
        return FASTOTA_DENY_UNKNOWN;
#else
        return 0; /* Preserve existing applications without a product policy. */
#endif
    }
    enum fastota_decision decision = product_guard(point, guard_context);
    return decision == FASTOTA_ALLOW ? 0 : denial_code(decision);
}

static uint8_t running_slot;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    uint32_t epoch, total, written, accepted, processed;
    uint32_t guard_token;
    bool reboot_held;
#ifdef CONFIG_FASTOTA_BATCH_ACK
    uint32_t announced;
    int64_t announced_at;
#endif
#ifdef CONFIG_FASTOTA_XZ
    bool preauthorized;
    uint32_t preview_size;
    uint8_t preview[HEADER_BYTES];
#endif
    uint8_t *extra;
    uint32_t rx_size, rx_origin;
    uint32_t ends[WINDOW]; /* absolute end offsets of unacknowledged packets */
    uint8_t first, count, state, error, digest[32], sequence;
#ifdef CONFIG_FASTOTA_RV_BULK
    bool bulk, paired, finish_pending;
#endif
    uint16_t rx_octets;
    uint16_t conn, payload;
    bool subscribed, dirty, displayed, committing, compressed, delta, compact, xz, fast;
    int64_t deadline, last_packet;
} s = {.conn = BLE_HS_CONN_HANDLE_NONE, .payload = 16};
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
#include "signed_entry.h"
#endif

/* Independent of the writer epoch. A hold can invalidate an outstanding
 * restart decision even while IDF is finishing a synchronous selection. */
static void renew_guard_locked(void) {
    static uint32_t serial;
    if (++serial == 0)
        ++serial;
    s.guard_token = serial;
}

static struct {
    bool open;
    esp_ota_handle_t handle;
    OtaInflate *z;
#ifdef CONFIG_FASTOTA_XZ
    uint32_t planned;
    const uint8_t *view;
    esp_partition_mmap_handle_t mapping;
#endif
    uint8_t *spare;
    bool can_grow;
    psa_hash_operation_t hash;
    uint32_t checked, erased_to, raw_size;
    bool hashing, sparse;
#ifdef CONFIG_FASTOTA_RV_BULK
    bool bound, scanning, direct;
    uint8_t trailer[32];
    psa_hash_operation_t readback;
    uint32_t scanned;
#endif
    uint32_t epoch;
} writer;

#ifdef CONFIG_FASTOTA_XZ
// The read-only map is owned by the poll task. Even a corrupt stream cannot
// read another partition, an unchecked page, or bytes beyond the slot.
const uint8_t *fastota_history(size_t offset, size_t count) {
    OtaInflate *z = writer.z;
    if (!z || !z->xz || !writer.view || offset > writer.checked || count > writer.checked - offset) {
        if (z)
            z->history_fault = true;
        return NULL;
    }
    return writer.view + offset;
}
#endif

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put32(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = v >> (8 * i);
}
static bool board_matches(const uint8_t *p) {
#ifdef CONFIG_ESPTOOLPY_FLASHSIZE_4MB
    if ((p[3] >> 4) != 2)
        return false;
#endif
    return p[0] == 0xe9 && p[1] && p[1] <= 16 && p[12] == 5 && !p[13] &&
           p[23] <= 1 && get32(p + 28) >= 256 && get32(p + 32) == 0xabcd5432 &&
           fastota_version_valid((const char *)p + 48) && memchr(p + 80, 0, 32) &&
           !strncmp((const char *)p + 80, product, 32);
}

/* Functions suffixed _locked access shared state while holding mux. No host,
 * hash or flash operation is issued inside this critical section. */
static void status_locked(uint8_t out[20]) {
    out[0] = 1;
    out[1] = s.state;
    out[2] = s.error;
    out[3] = s.fast ? WINDOW : LEGACY_WINDOW;
    put32(out + 4, s.written);
    put32(out + 8, s.total);
    put32(out + 12, target ? target->size : 0);
    uint16_t payload = s.payload + (s.fast ? 3 : 0);
    out[16] = payload;
    out[17] = payload >> 8;
    out[18] = running_slot;
    out[19] = 0xc3;
}
static void transition_locked(uint8_t state, int64_t deadline) {
    s.state = state;
#ifdef CONFIG_FASTOTA_BATCH_ACK
    s.announced_at = 0;
    s.announced = 0;
#endif
    s.deadline = deadline;
    s.dirty = true;
    s.displayed = false;
}
static void fail_locked(uint8_t error) {
    if (s.committing || s.state == FASTOTA_READY || s.state == FASTOTA_ERROR)
        return;
    ++s.epoch;
    s.guard_token = 0;
    s.reboot_held = false;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    grant_active = false; /* Even an incomplete or cancelled BEGIN spends the grant. */
    if (listening)
        collected = 7; /* Reconnect for a fresh challenge. */
#endif
    s.error = error;
    memset(s.digest, 0, sizeof s.digest);
    transition_locked(FASTOTA_ERROR, 0);
}
static void expire_locked(int64_t now) {
    if (s.state != FASTOTA_READY && s.deadline && now >= s.deadline)
        fail_locked(ERR_CANCEL);
}
void fastota_snapshot(uint8_t status[20], uint8_t digest[32]) {
    portENTER_CRITICAL(&mux);
    status_locked(status);
    s.displayed = s.state == FASTOTA_CONFIRM;
    if (s.displayed)
        memcpy(digest, s.digest, 32);
    else
        memset(digest, 0, 32);
    portEXIT_CRITICAL(&mux);
}
bool fastota_preerase(const uint8_t digest[32]) {
#ifdef CONFIG_FASTOTA_XZ
    // Called by the trusted maintenance task only. Never expose as a GATT command.
    esp_ota_img_states_t state;
    if (!digest || !base_size || !target || target->encrypted || target->erase_size != BLOCK ||
        base != esp_ota_get_boot_partition() ||
        esp_ota_get_state_partition(base, &state) != ESP_OK || state != ESP_OTA_IMG_VALID)
        return false;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(now);
    bool ok = s.state == FASTOTA_CONFIRM && s.preview_size && s.displayed && !s.preauthorized &&
              s.subscribed && s.conn != BLE_HS_CONN_HANDLE_NONE && !memcmp(digest, s.digest, 32);
    if (ok)
        s.preauthorized = true;
    portEXIT_CRITICAL(&mux);
    return ok;
#else
    (void)digest;
    return false;
#endif
}
bool fastota_approve(const uint8_t digest[32]) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(now);
    bool ok = s.state == FASTOTA_CONFIRM && s.displayed && s.subscribed &&
              s.conn != BLE_HS_CONN_HANDLE_NONE && digest && !memcmp(digest, s.digest, 32);
    if (ok)
        transition_locked(FASTOTA_PREPARE, now + 30000000);
    portEXIT_CRITICAL(&mux);
    return ok;
}
void fastota_cancel(void) {
    portENTER_CRITICAL(&mux);
    if (s.state != FASTOTA_IDLE || s.guard_token)
        fail_locked(ERR_CANCEL);
    portEXIT_CRITICAL(&mux);
}

uint32_t fastota_guard_token(void) {
    if (xPortInIsrContext())
        return 0;
    portENTER_CRITICAL(&mux);
    uint32_t token = s.guard_token;
    portEXIT_CRITICAL(&mux);
    return token;
}

bool fastota_revoke(uint32_t token, enum fastota_decision reason) {
    if (!token || xPortInIsrContext())
        return false;
    portENTER_CRITICAL(&mux);
    bool active = token == s.guard_token;
    if (active) {
        if (s.committing || s.state == FASTOTA_READY) {
            s.reboot_held = true;
            renew_guard_locked(); /* Invalidate even a pending local release. */
        } else {
            s.guard_token = 0;
            fail_locked(denial_code(reason));
        }
    }
    portEXIT_CRITICAL(&mux);
    return active;
}

bool fastota_resume_reboot(uint32_t token) {
    if (!token || xPortInIsrContext())
        return false;
    portENTER_CRITICAL(&mux);
    bool held = token == s.guard_token && s.state == FASTOTA_READY && s.reboot_held;
    if (held)
        s.reboot_held = false;
    portEXIT_CRITICAL(&mux);
    return held;
}

static uint8_t addr_type;
static int gap_event(struct ble_gap_event *event, void *arg);
#ifdef CONFIG_FASTOTA_REVERSE
#include "fastota_reverse.h"
#endif

#if defined(CONFIG_FASTOTA_RV_BULK) && defined(CONFIG_FASTOTA_REVERSE)
#include "fastota_bulk.h"

static void bulk_update(uint16_t conn, uint32_t epoch, int64_t now, uint32_t received,
                        uint32_t remaining, bool draining, bool warming) {
    static OtaBulk policy;
    if (warming && !bulk_warm_pending(&policy, epoch))
        return;
    if (policy.epoch == epoch && (policy.done || now < policy.check_at))
        return;
    struct ble_gap_conn_desc link;
    if (ble_gap_conn_find(conn, &link))
        return;
    if (policy.epoch != epoch) {
        uint8_t tx = 0, rx = 0;
        if (ble_gap_read_le_phy(conn, &tx, &rx) || tx != 2 || rx != 2 ||
            link.conn_itvl != BULK_SHORT) {
            // PHY negotiation may still be in progress before BEGIN.
            if (!warming)
                policy = (OtaBulk){.epoch = epoch, .done = true};
            return;
        }
    }
    uint16_t interval = bulk_next(&policy, epoch, now, link.conn_itvl, received, remaining, draining, warming);
    if (!interval)
        return;
    // The central specifies its event budget in 0.625 ms units.
    const struct ble_gap_upd_params params = {
        .itvl_min = interval, .itvl_max = interval, .supervision_timeout = 400,
        .min_ce_len = 2 * interval, .max_ce_len = 2 * interval,
    };
    bool requested = ble_gap_update_params(conn, &params) == 0;
    bulk_result(&policy, now, interval, requested);
    // Leave room for service discovery and the peer's first update.
    if (warming && requested && policy.step == 1)
        policy.check_at = now + 180000;
}
#endif

static int finish_header_locked(const uint8_t *p, uint16_t n, int64_t now) {
    if (s.state != FASTOTA_HEADER)
        return ERR_PROTOCOL;
#ifdef CONFIG_FASTOTA_XZ
    if (n == 22 + HEADER_BYTES) {
        uint32_t size = get32(p + 18);
        if (s.delta || !s.compressed || size < 65536 || size > target->size)
            return ERR_LENGTH;
        if (!board_matches(p + 22))
            return ERR_IMAGE;
        s.preview_size = size;
        memcpy(s.preview, p + 22, HEADER_BYTES);
    } else
#endif
    if (n != 18)
        return ERR_LENGTH;
    memcpy(s.digest + 15, p + 1, 17);
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (grant_active) {
        grant_active = false;
        if (now >= grant_deadline || memcmp(grant.digest, s.digest, 32))
            return ERR_IMAGE;
        transition_locked(FASTOTA_PREPARE, now + 30000000);
        return 0;
    }
#endif
    transition_locked(FASTOTA_CONFIRM, now + 120000000);
    return 0;
}

static int control_locked(const uint8_t *p, uint16_t n, int64_t now) {
    switch (p[0]) {
#ifdef CONFIG_FASTOTA_REVERSE
    case 9:
        return reverse_request(p, n, now);
#endif
#ifdef CONFIG_FASTOTA_XZ
#ifdef CONFIG_FASTOTA_RV_BULK
    case 0x8b: // BF01 single-write FT01/XZ01 header with bounded preview.
    case 0x8c: // BF02 uses the same preview and ordered finish for shorter images.
#endif
    case 10: case 0x8a:
#endif
    case 0x81: case 0x86: case 0x87: case 0x88:
    case 8: /* DP02 compact COPY records */
    case 7: /* DP01 against the running application */
    case 6: /* zlib wire length, SHA-256 of the original application */
    case 1:
        if (s.state != FASTOTA_IDLE && s.state != FASTOTA_ERROR)
            return ERR_PROTOCOL;
#ifdef CONFIG_FASTOTA_REVERSE
        if (rv.phase != NORMAL && rv.phase != LINKED)
            return ERR_PROTOCOL;
#endif
        uint8_t mode = p[0] & 0x7f;
        bool paired = false;
#ifdef CONFIG_FASTOTA_RV_BULK
        if (p[0] == 0x8b || p[0] == 0x8c) {
            if (n != 42 + HEADER_BYTES || p[20] != 2)
                return ERR_LENGTH;
            uint32_t wire = get32(p + 1);
            if (p[0] == 0x8b ? wire < 512u * 1024 :
                (wire < 128u * 1024 || wire >= 512u * 1024))
                return ERR_LENGTH;
            paired = true;
            mode = 10;
        }
#endif
        unsigned minimum = mode == 10 ? 32 : mode >= 7 ? 44 : mode == 6 ? 12 : MIN_IMAGE;
        if ((!paired && n != 20) || get32(p + 1) < minimum || get32(p + 1) > target->size)
            return ERR_LENGTH;
        if ((mode == 7 || mode == 8) && !base_size)
            return ERR_IMAGE;
        ++s.epoch;
        if (!s.guard_token) /* A live SG01 grant already has a token. */
            renew_guard_locked();
        s.error = 0;
        s.fast = (p[0] & 0x80) != 0;
        s.sequence = 0;
        s.compressed = mode != 1;
        s.xz = mode == 10;
        s.delta = mode == 7 || mode == 8;
        s.compact = mode == 8;
        s.total = get32(p + 1);
#ifdef CONFIG_FASTOTA_RV_BULK
        s.paired = paired;
        s.finish_pending = false;
#endif
#if defined(CONFIG_FASTOTA_RV_BULK) && defined(CONFIG_FASTOTA_REVERSE)
        s.bulk = bulk_eligible(rv.short_interval, rv.phase == LINKED && rv.conn == s.conn,
                               s.fast, s.xz, s.total, s.payload, s.rx_octets);
#endif
#ifdef CONFIG_FASTOTA_XZ
        s.preauthorized = false;
        s.preview_size = 0;
#endif
        s.accepted = s.written = s.processed = s.first = s.count = 0;
        memcpy(s.digest, p + 5, 15);
        transition_locked(FASTOTA_HEADER, now + 15000000);
        if (paired)
            return finish_header_locked(p + 20, n - 20, now);
        return 0;
    case 2:
        return finish_header_locked(p, n, now);
    case 3:
        if (n != 1)
            return ERR_LENGTH;
        if (s.state != FASTOTA_RECEIVE)
            return ERR_PROTOCOL;
#ifdef CONFIG_FASTOTA_RV_BULK
        // An ordered COMMIT may follow the last FT01 write before the
        // worker drains it. It grants no credit and never selects a slot.
        if (s.paired && s.finish_pending)
            return ERR_PROTOCOL;
        if (s.paired && s.accepted == s.total && s.written < s.total) {
            s.finish_pending = true;
            return 0;
        }
#endif
        if (s.written != s.total)
            return ERR_LENGTH;
        transition_locked(FASTOTA_VERIFY, now + 30000000);
        return 0;
    case 4:
        if (n != 1)
            return ERR_LENGTH;
        if (s.state == FASTOTA_READY || s.committing)
            return ERR_PROTOCOL;
        fail_locked(ERR_CANCEL);
        return 0;
    case 5:
        if (n != 1 || s.state != FASTOTA_READY)
            return ERR_PROTOCOL;
        /* Let the ATT write response leave before restarting. */
        if (s.deadline > now + 150000)
            s.deadline = now + 150000;
        return 0;
    default:
        return ERR_PROTOCOL;
    }
}
// The base ring doubles as verification scratch after the final ACK. Large
// compressed transfers may temporarily append a second region. Both regions
// consist of whole flash pages, so decoder inputs never span an allocation.
static uint8_t *rx_at(unsigned pos) {
    return pos < RING ? ring + pos : s.extra + (pos - RING);
}
static int data_locked(const struct os_mbuf *om, uint16_t n, int64_t now) {
    if (s.state != FASTOTA_RECEIVE)
        return ERR_PROTOCOL;
    // ATT Write Commands are ordered. F1 numbers packets modulo 256,
    // keeping the unacknowledged window strictly below the sequence space.
    unsigned header = s.fast ? 1 : 4;
    if (n <= header || n > s.payload + 4)
        return ERR_LENGTH;
    // Most writes have a contiguous prefix. A fragmented prefix needs at
    // most four temporary bytes. Never retain a NimBLE buffer after return.
    uint8_t split[4];
    const uint8_t *p = om->om_data;
    if (om->om_len < header) {
        if (os_mbuf_copydata(om, 0, header, split))
            return ERR_LENGTH;
        p = split;
    }
    if (s.fast ? p[0] != s.sequence : get32(p) != s.accepted)
        return ERR_LENGTH;
    unsigned len = n - header;
    if (len > s.total - s.accepted)
        return ERR_LENGTH;
    if (s.count >= (s.fast ? WINDOW : LEGACY_WINDOW))
        return ERR_RESOURCE;
    if (s.accepted - s.processed + len > s.rx_size)
        return ERR_RESOURCE;
    unsigned pos = (s.accepted - s.rx_origin) % s.rx_size;
    unsigned boundary = pos < RING ? RING : s.rx_size;
    unsigned first = len < boundary - pos ? len : boundary - pos;
    // A single copy into the writer/decoder buffer, even if ATT spans
    // multiple mbufs. Publish the new offset only after both spans succeed.
    if (om->om_len == n && first == len)
        memcpy(rx_at(pos), p + header, len);
    else if (os_mbuf_copydata(om, header, first, rx_at(pos)) ||
             (len > first && os_mbuf_copydata(om, header + first, len - first,
                                               rx_at(boundary % s.rx_size))))
        return ERR_LENGTH;
    if (!s.compressed && ((!s.accepted && ring[0] != 0xe9) ||
        (s.accepted < HEADER_BYTES && s.accepted + len >= HEADER_BYTES && !board_matches(ring))))
        return ERR_IMAGE;
    s.accepted += len;
    s.ends[(s.first + s.count) % WINDOW] = s.accepted;
    ++s.sequence;
    ++s.count;
    s.last_packet = now;
    s.deadline = now + 30000000;
    return 0;
}

static int write_chr(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)attr;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (listening) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
#endif
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    const struct os_mbuf *om = ctxt->om;
    uint16_t n = om ? OS_MBUF_PKTLEN(om) : 0;
#ifdef CONFIG_FASTOTA_RV_BULK
    uint8_t control[42 + HEADER_BYTES];
#elif defined(CONFIG_FASTOTA_XZ)
    uint8_t control[22 + HEADER_BYTES];
#else
    uint8_t control[20];
#endif
    bool bad = !n || n > 4 + PAYLOAD ||
               (!arg && (n > sizeof control || os_mbuf_copydata(om, 0, n, control)));
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    if (conn != s.conn || conn == BLE_HS_CONN_HANDLE_NONE || !s.subscribed) {
        portEXIT_CRITICAL(&mux);
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    expire_locked(now);
    int error = bad ? ERR_LENGTH : arg ? data_locked(om, n, now) : control_locked(control, n, now);
    if (error)
        fail_locked(error);
    portEXIT_CRITICAL(&mux);
    if (!error)
        return 0;
    if (error == ERR_RESOURCE)
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    return error == ERR_LENGTH ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN : BLE_ATT_ERR_WRITE_NOT_PERMITTED;
}
static int read_status(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn;
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR)
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    uint8_t status[20];
    portENTER_CRITICAL(&mux);
    status_locked(status); /* A remote read must never count as a local display. */
    portEXIT_CRITICAL(&mux);
    return os_mbuf_append(ctxt->om, status, sizeof status) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

// Separate read-only capability keeps legacy STATUS and commands unchanged.
static int read_codec(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn;
    (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    if (arg)
        return os_mbuf_append(ctxt->om, identity, base_size ? sizeof identity : 0) ?
               BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    return os_mbuf_append(ctxt->om, "ZL01", 4) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}
// Optional negotiated extension. Values after the marker describe the
// current connection, not the parameters requested by the peripheral.
static int read_fast(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    uint8_t info[10] = {'F','T','0','1'};
#ifndef FASTOTA_HOST_TEST
    struct ble_gap_conn_desc desc;
    if (!ble_gap_conn_find(conn, &desc)) {
        info[4] = desc.conn_itvl;
        info[5] = desc.conn_itvl >> 8;
    }
    (void)ble_gap_read_le_phy(conn, &info[6], &info[7]);
    portENTER_CRITICAL(&mux);
    info[8] = s.rx_octets;
    info[9] = s.rx_octets >> 8;
    portEXIT_CRITICAL(&mux);
#else
    (void)conn;
#endif
    return os_mbuf_append(ctxt->om, info, sizeof info) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}
static int read_extension(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn;
    (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    const char *text = arg ? (const char *)arg : product;
    return os_mbuf_append(ctxt->om, text, strlen(text)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

#ifdef CONFIG_FASTOTA_RV_BULK
// RB01, a bounded public snapshot, keeps the original STATUS intact.
// The product field is always zero-padded.
static const ble_uuid128_t bulk_uuid = OTA_UUID(17), paired_uuid = OTA_UUID(19),
                           short_pair_uuid = OTA_UUID(20);
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
static const ble_uuid128_t radio_uuid = OTA_UUID(18);
#endif
static int read_bulk(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR || !product)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    uint8_t name[32] = {0};
    size_t length = strlen(product);
    if (!length || length >= sizeof name)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    memcpy(name, product, length);
    uint8_t present = base_size != 0;
    if (os_mbuf_append(ctxt->om, "RB01", 4) ||
        read_status(conn, attr, ctxt, arg) || read_fast(conn, attr, ctxt, arg) ||
        os_mbuf_append(ctxt->om, name, sizeof name) ||
        os_mbuf_append(ctxt->om, &present, 1) ||
        (present && os_mbuf_append(ctxt->om, identity + 4, 32)))
        return BLE_ATT_ERR_INSUFFICIENT_RES;
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    if (rv.report_map && rv.phase == LINKED && rv.conn == conn) {
        uint8_t map[5];
        uint8_t applied = ble_hs_hci_read_chan_map(conn, map) ? RF_UNKNOWN : ota_profile(map);
        if (os_mbuf_append(ctxt->om, &applied, 1))
            return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
#endif
    return 0;
}
#endif

static uint16_t status_handle;
static const struct ble_gatt_chr_def characteristics[] = {
    {.uuid = &control_uuid.u, .flags = BLE_GATT_CHR_F_WRITE, .access_cb = write_chr},
    {.uuid = &data_uuid.u, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE, .access_cb = write_chr, .arg = &s},
    {.uuid = &status_uuid.u, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
     .val_handle = &status_handle, .access_cb = read_status},
    {.uuid = &codec_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_codec},
    {.uuid = &base_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_codec, .arg = identity},
    {.uuid = &fast_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_fast},
    {.uuid = &copy_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "DP02"},
    {.uuid = &product_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension},
#ifdef CONFIG_FASTOTA_REVERSE
    {.uuid = &reverse_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "RV01"},
#endif
#ifdef CONFIG_FASTOTA_XZ
    {.uuid = &xz_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "XZ01"},
    {.uuid = &prepare_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "PE01"},
#endif
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    {.uuid = &entry_uuid.u, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE, .access_cb = entry_access},
#endif
#ifdef CONFIG_FASTOTA_RV_BULK
    {.uuid = &bulk_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_bulk},
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    {.uuid = &radio_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "RF01"},
#endif
    {.uuid = &paired_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "BF01"},
    {.uuid = &short_pair_uuid.u, .flags = BLE_GATT_CHR_F_READ, .access_cb = read_extension, .arg = "BF02"},
#endif
    {0}};
static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &service_uuid.u, .characteristics = characteristics},
    {0}};

static struct ble_npl_callout host_timer;
static bool synced, closing_link;
static void advertise(void) {
    struct ble_hs_adv_fields adv = {.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
                                    .uuids128 = &service_uuid, .num_uuids128 = 1, .uuids128_is_complete = 1};
    struct ble_hs_adv_fields scan = {.name = (const uint8_t *)CONFIG_FASTOTA_NAME, .name_len = sizeof CONFIG_FASTOTA_NAME - 1,
                                     .name_is_complete = 1};
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                        .itvl_min = 32, .itvl_max = 32}; /* 20 ms in maintenance mode */
    if (!ble_gap_adv_set_fields(&adv) && !ble_gap_adv_rsp_set_fields(&scan))
        ble_gap_adv_start(addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
}
static void schedule_host(unsigned ms) {
    ble_npl_callout_reset(&host_timer, ble_npl_time_ms_to_ticks32(ms));
}
static void acknowledge_locked(uint32_t ack) {
    if (ack <= s.written)
        return;
    s.written = ack;
    while (s.count && s.ends[s.first] <= ack) {
        s.first = (s.first + 1) % WINDOW;
        --s.count;
    }
    s.dirty = true;
}
/* Run only on NimBLE's task. Never queue a notification containing an old
 * connection handle. A busy controller retries the latest cumulative status. */
static void host_work(struct ble_npl_event *event) {
    (void)event;
    if (!synced)
        return;
    int64_t timestamp = esp_timer_get_time();
    uint8_t status[20];
    portENTER_CRITICAL(&mux);
    uint16_t conn = s.conn;
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    bool inspect = conn != BLE_HS_CONN_HANDLE_NONE && rv.phase == NORMAL && s.state == FASTOTA_IDLE;
#endif
    // A slow erase can block the writer for several connection events.
    // Credit only already buffered bytes and leave a whole window free.
    // The last byte always waits for the writer's readback. Compressed
    // streams get normal credits from flush(), so only intervene if
    // a stalled writer is holding at least half of a window.
    if (s.state == FASTOTA_RECEIVE && s.rx_size > RING &&
        (!s.compressed || s.count >= WINDOW / 2) && s.accepted - s.written >= BLOCK) {
        uint32_t limit = s.processed + s.rx_size - RING;
        uint32_t ack = s.accepted < limit ? s.accepted : limit;
        acknowledge_locked(ack < s.total ? ack : s.total - 1);
    }
    /* IDLE is obtained by the initial read. Do not send a delayed IDLE after
     * the client has already written the first header. */
    bool notify = s.subscribed && s.dirty && s.state != FASTOTA_IDLE;
#ifdef CONFIG_FASTOTA_BATCH_ACK
    // Batch only intermediate FT01 progress on a continuously fed link.
    // Report state transitions, retries and the last ACK immediately.
    // With 494-byte FT01 payloads a 12 KiB credit consumes only 25 of
    // 64 packets. Small windows still make progress via the idle deadline.
    bool wide_full = s.compressed && !s.delta && s.payload >= 480 && s.total >= 65536;
    if (notify && s.state == FASTOTA_RECEIVE && s.fast && s.announced_at &&
        s.written > s.announced && s.written < s.total &&
        s.written - s.announced < (wide_full ? 12288u : 4096u) &&
        timestamp - s.announced_at < (wide_full ? 155000 : 40000) &&
        timestamp - s.last_packet < (wide_full ? 24000 : 12000))
        notify = false;
#endif
#if defined(CONFIG_FASTOTA_RV_BULK) && defined(CONFIG_FASTOTA_REVERSE)
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    bool warm = rv.warm_intervals && rv.phase == LINKED && rv.conn == conn &&
                s.state == FASTOTA_IDLE && s.subscribed && s.rx_octets == 251 && s.payload >= 491;
#endif
    bool tune = s.bulk && s.state >= FASTOTA_HEADER && s.state <= FASTOTA_RECEIVE &&
                rv.phase == LINKED && rv.conn == conn;
    uint32_t epoch = s.epoch, received = s.accepted, remaining = s.total - s.accepted;
    bool draining = s.rx_size < RING || s.accepted - s.processed > s.rx_size - RING;
#endif
    bool ready = s.state == FASTOTA_READY || s.committing;
    bool close = s.state == FASTOTA_READY && s.deadline - timestamp <= 75000;
    if (notify) {
        status_locked(status);
#ifdef CONFIG_FASTOTA_BATCH_ACK
        s.announced = s.written;
        s.announced_at = timestamp;
#endif
        s.dirty = false;
    }
    portEXIT_CRITICAL(&mux);
#if defined(CONFIG_FASTOTA_RV_BULK) && defined(CONFIG_FASTOTA_REVERSE)
    if (tune)
        bulk_update(conn, epoch, timestamp, received, remaining, draining, false);
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    else if (warm)
        // BEGIN advances epoch once. Keep the negotiated steps on this
        // connection only. No image, credits or flash operations are involved.
        bulk_update(conn, epoch + 1, timestamp, 0, 0, false, true);
#endif
#endif
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    if (inspect) ota_observe(&radio, timestamp, conn, ble_hs_hci_read_chan_map);
#endif
    bool reversing = false;
#ifdef CONFIG_FASTOTA_REVERSE
    reversing = reverse_active(esp_timer_get_time());
#endif
    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        if (!ready && !reversing && !ble_gap_adv_active())
            advertise();
    } else if (notify) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(status, sizeof status);
        if (!om || ble_gatts_notify_custom(conn, status_handle, om)) {
            portENTER_CRITICAL(&mux);
#ifdef CONFIG_FASTOTA_BATCH_ACK
            s.announced_at = 0;
#endif
            s.dirty = true;
            portEXIT_CRITICAL(&mux);
        }
    }
    // A reboot of the link central without a terminate indication can
    // leave a stale connection cached on the other end for several seconds.
    // Allow the control response to leave before closing the link.
    if (close && !closing_link && conn != BLE_HS_CONN_HANDLE_NONE &&
        !ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM))
        closing_link = true;
    schedule_host(conn == BLE_HS_CONN_HANDLE_NONE && !reversing ? 100 : 5);
}
static void disconnect_locked(void) {
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (s.state == FASTOTA_IDLE)
        s.guard_token = 0;
    collected = 0;
    grant_active = false;
#endif
    s.conn = BLE_HS_CONN_HANDLE_NONE;
    s.subscribed = false;
    s.payload = 16;
    if (s.state != FASTOTA_IDLE)
        fail_locked(ERR_CANCEL);
}
static void tune_link(uint16_t conn) {
    const struct ble_gap_upd_params params = {.itvl_min = 12, .itvl_max = 12, .supervision_timeout = 400};
    /* All requests are optional. ATT stays at 23 until the central exchanges MTU. */
    (void)ble_gap_set_data_len(conn, 251, 2120);
#ifdef CONFIG_BT_NIMBLE_LL_CFG_FEAT_LE_2M_PHY
    (void)ble_gap_set_prefered_le_phy(conn, BLE_HCI_LE_PHY_2M_PREF_MASK, BLE_HCI_LE_PHY_2M_PREF_MASK, 0);
#endif
    (void)ble_gap_update_params(conn, &params);
}
static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    bool reversed = false;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (listening && event->type == BLE_GAP_EVENT_CONNECT && !event->connect.status)
        esp_fill_random(pending_ticket.challenge, sizeof pending_ticket.challenge);
#endif
#ifdef CONFIG_FASTOTA_REVERSE
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    if (event->type == BLE_GAP_EVENT_CONNECT && !event->connect.status && rv.phase == NORMAL) {
        radio.observed = false;
        radio.refresh = 0;
    }
#endif
    reverse_event(event);
    reversed = rv.phase != NORMAL;
#endif
    portENTER_CRITICAL(&mux);
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (!event->connect.status && !s.committing && s.state != FASTOTA_READY) {
            ++s.epoch;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
            if (listening) {
                collected = 0;
                renew_guard_locked(); /* This connection owns the SG01 challenge. */
            } else if (!grant_active)
#endif
                s.guard_token = 0;
            s.conn = event->connect.conn_handle;
            s.subscribed = false;
            s.payload = 16;
            s.fast = false;
            s.rx_octets = 0;
            s.total = s.written = s.error = 0;
            transition_locked(FASTOTA_IDLE, 0);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        if (s.conn == event->disconnect.conn.conn_handle)
            disconnect_locked();
        break;
#ifndef FASTOTA_HOST_TEST
    case BLE_GAP_EVENT_DATA_LEN_CHG:
        // A single peripheral connection. IDF 6.0.2 does not populate the
        // handle in the length-change event on every controller.
        if (s.conn != BLE_HS_CONN_HANDLE_NONE)
            s.rx_octets = event->data_len_chg.max_rx_octets;
        break;
#endif
    case BLE_GAP_EVENT_MTU:
        if (event->mtu.conn_handle == s.conn && event->mtu.channel_id == BLE_L2CAP_CID_ATT) {
            unsigned mtu = event->mtu.value;
            s.payload = mtu < 23 ? 16 : mtu > MTU ? PAYLOAD : mtu - 7;
            s.dirty = true;
        }
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.conn_handle == s.conn && event->subscribe.attr_handle == status_handle) {
            if (s.subscribed && !event->subscribe.cur_notify && s.state != FASTOTA_IDLE)
                fail_locked(ERR_CANCEL);
            s.subscribed = event->subscribe.cur_notify;
            s.dirty = true;
        }
        break;
    default:
        portEXIT_CRITICAL(&mux);
        return 0;
    }
    portEXIT_CRITICAL(&mux);
    if (event->type == BLE_GAP_EVENT_CONNECT && !event->connect.status && !reversed)
        tune_link(event->connect.conn_handle);
    schedule_host(1);
    return 0;
}
static void on_sync(void) {
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &addr_type))
        return;
#if defined(CONFIG_BT_NIMBLE_LL_CFG_FEAT_LE_2M_PHY) && !defined(FASTOTA_HOST_TEST)
    (void)ble_gap_set_prefered_default_le_phy(BLE_HCI_LE_PHY_2M_PREF_MASK, BLE_HCI_LE_PHY_2M_PREF_MASK);
#endif
    synced = true;
    closing_link = false;
    (void)ble_att_set_preferred_mtu(MTU);
    schedule_host(1);
}
static void on_reset(int reason) {
    (void)reason;
    synced = false;
#ifdef CONFIG_FASTOTA_RV_AUTO_CHANNELS
    radio = (OtaRadio){0};
#endif
#ifdef CONFIG_FASTOTA_REVERSE
    rv.phase = NORMAL;
#endif
    portENTER_CRITICAL(&mux);
    disconnect_locked();
    portEXIT_CRITICAL(&mux);
}
static void host_task(void *arg) {
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static bool valid_slot(const esp_partition_t *part, unsigned slot) {
    return part && part->type == ESP_PARTITION_TYPE_APP &&
           part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot &&
           !(part->address % 65536) && !(part->size % BLOCK) && part->size >= 65536;
}
bool fastota_start(void) {
#ifdef CONFIG_FASTOTA_RV_BULK
    // This is a second guard. Check compatibility before flashing the
    // profile: the system initializes the flash driver before app_main.
    uint32_t jedec;
    if (esp_flash_read_id(NULL, &jedec) != ESP_OK || jedec != 0x464016)
        return false;
#endif
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *data =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (ring || !running || !data || data->size != 2 * BLOCK)
        return false;
#ifdef CONFIG_FASTOTA_DEDICATED
    // On a TEST boot the app selected by otadata remains our protected base.
    // Never use esp_ota_get_next_update_partition(NULL) from a third slot.
    const esp_partition_t *loader = running;
    if (loader->type != ESP_PARTITION_TYPE_APP || loader->subtype != ESP_PARTITION_SUBTYPE_APP_TEST)
        return false;
    running = esp_ota_get_boot_partition();
    if (!running)
        return false;
    esp_ota_img_states_t trial;
    if (esp_ota_get_state_partition(running, &trial) == ESP_OK &&
        (trial == ESP_OTA_IMG_NEW || trial == ESP_OTA_IMG_PENDING_VERIFY))
        return false;
#endif
    running_slot = running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1;
    target = esp_ota_get_next_update_partition(running);
    if (!valid_slot(running, running_slot) || !valid_slot(target, 1 - running_slot) ||
        running->size != target->size || running != esp_ota_get_boot_partition() ||
        (running->address < target->address ? target->address - running->address :
                                            running->address - target->address) < target->size)
        return false;
#ifdef CONFIG_FASTOTA_DEDICATED
    _Static_assert(sizeof(CONFIG_FASTOTA_TARGET_PROJECT) <= 32, "Project name exceeds ESP app descriptor");
    static const char expected_product[32] = CONFIG_FASTOTA_TARGET_PROJECT;
    product = expected_product;
#else
    product = esp_app_get_description()->project_name;
#endif
    if (!product[0] || !memchr(product, 0, 32))
        return false;
    // The optional listener shares the GATT table to keep handles stable across reboot.
    // Cache a checked identity once, outside GAP callbacks. If unavailable,
    // disable deltas and leave both full-image modes operational.
    base = running;
    base_size = 0;
    esp_partition_pos_t position = {.offset = base->address, .size = base->size};
    esp_image_metadata_t meta;
    if (esp_image_get_metadata(&position, &meta) == ESP_OK && meta.image_len <= base->size &&
        esp_partition_get_sha256(base, identity + 4) == ESP_OK)
        base_size = meta.image_len;
    ring = malloc(RING + BLOCK); /* tail reserved for immediate Flash readback */
    if (!ring || psa_crypto_init() != PSA_SUCCESS || nimble_port_init() != ESP_OK)
        goto fail;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(CONFIG_FASTOTA_NAME) || ble_gatts_count_cfg(services) ||
        ble_gatts_add_svcs(services) ||
        ble_npl_callout_init(&host_timer, nimble_port_get_dflt_eventq(), host_work, NULL))
        goto fail;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
    return true;
fail:
    free(ring);
    ring = NULL;
    return false;
}

static bool current(uint32_t epoch) {
    portENTER_CRITICAL(&mux);
    bool ok = epoch == s.epoch;
    portEXIT_CRITICAL(&mux);
    return ok;
}
static uint8_t ota_error(esp_err_t rc) {
    if (rc == ESP_ERR_NO_MEM)
        return ERR_RESOURCE;
    return rc == ESP_ERR_OTA_VALIDATE_FAILED ? ERR_IMAGE : ERR_FLASH;
}
#ifdef CONFIG_FASTOTA_XZ
static bool dense_xz_tail(uint32_t offset, uint32_t length);

// PE01 uses explicit erase planning. Only the poll task advances
// erased_to, and only after each erase has succeeded.
static esp_err_t erase_next(uint32_t epoch) {
    const uint32_t pos = writer.erased_to;
    if (pos >= writer.planned)
        return ESP_OK;
    if (!current(epoch))
        return ESP_FAIL;
    const uint32_t left = writer.planned - pos;
    const bool group = left >= 65536 || dense_xz_tail(pos, writer.planned);
    const uint32_t span = group ? 65536 : (left + BLOCK - 1) & ~(BLOCK - 1u);
    if (pos > target->size || span > target->size - pos)
        return ESP_FAIL;
    typedef uint32_t word_t __attribute__((may_alias));
    const word_t *w = (const word_t *)(writer.view + pos);
    for (unsigned i = 0; i < span / sizeof(*w); ++i) {
        if (w[i] == UINT32_MAX)
            continue;
        if (!current(epoch) || esp_partition_erase_range(target, pos, span) != ESP_OK)
            return ESP_FAIL;
        break;
    }
    if (!current(epoch))
        return ESP_FAIL;
    writer.erased_to = pos + span;
    return ESP_OK;
}

static esp_err_t prepare_erase(uint32_t epoch, uint32_t planned) {
    writer.planned = 0;
    if (!planned || !writer.view || target->encrypted || target->erase_size != BLOCK)
        return ESP_OK;
    // esp_ota_begin has checked the slot and invalidated the old selection.
    // Retire the empty handle before taking over erase planning.
    esp_err_t rc = esp_ota_abort(writer.handle);
    if (rc != ESP_OK)
        return rc;
    writer.open = false;
#if defined(CONFIG_FASTOTA_RV_BULK) && !defined(CONFIG_SECURE_BOOT) && \
    !defined(CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT) && !defined(CONFIG_SECURE_FLASH_ENC_ENABLED) && \
    !defined(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK)
    // For mapped, unencrypted, hash-bound PE01 images we own the erase
    // range. Write directly and let esp_ota_set_boot_partition run IDF's
    // mandatory image verification once, immediately before selection.
    if (writer.bound && !esp_cpu_dbgr_is_attached()) {
        writer.direct = true;
        writer.planned = planned;
        return current(epoch) ? ESP_OK : ESP_FAIL;
    }
#endif
    rc = esp_ota_resume(target, 0, 0, &writer.handle);
    if (rc != ESP_OK)
        return rc;
    writer.open = true;
    writer.planned = planned;
#ifdef CONFIG_FASTOTA_RV_BULK
    // The first flush erases block zero before any write. The host can
    // already fill the receive FIFO during the first sector operation.
    if (writer.bound)
        return current(epoch) ? ESP_OK : ESP_FAIL;
#endif
    rc = erase_next(epoch);
#ifdef CONFIG_FASTOTA_PREERASE_ALL
    while (rc == ESP_OK && writer.erased_to < planned)
        rc = erase_next(epoch);
#endif
    return rc;
}
#endif

static void prepare(uint32_t epoch, bool compressed, bool delta, bool compact, bool use_xz) {
    if (compressed)
        writer.z = decoder_create(use_xz, delta);
    if (writer.z) {
        writer.z->delta = delta;
        writer.z->compact = compact;
    }
    esp_err_t rc = compressed && (!writer.z || !decoder_init(writer.z, use_xz)) ? ESP_ERR_NO_MEM :
                   esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &writer.handle);
    writer.open = rc == ESP_OK;
    writer.checked = writer.erased_to = 0;
    writer.sparse = false;
#ifdef CONFIG_FASTOTA_XZ
    if (writer.open) {
        // Compare sectors and verify writes in place, without reading each
        // sector into a temporary page. Only the XZ history needs a mapping.
        const void *view = NULL;
        esp_err_t mapped = esp_partition_mmap(target, 0, target->size, ESP_PARTITION_MMAP_DATA,
                                              &view, &writer.mapping);
        if (mapped == ESP_OK)
            writer.view = view;
        else if (use_xz)
            rc = mapped;
    }
#endif
    if (writer.open && rc == ESP_OK) {
        writer.hash = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
        writer.hashing = psa_hash_setup(&writer.hash, PSA_ALG_SHA_256) == PSA_SUCCESS;
        if (!writer.hashing) {
            psa_hash_abort(&writer.hash);
            rc = ESP_ERR_NO_MEM;
        }
    }
    // Delta copies benefit from aligned erases. Full streams benefit from
    // short writes and an optional elastic queue for variable-ratio assets.
    // Both paths work with the inline 4 KiB page and the small input ring.
    unsigned queue = RING;
    if (writer.z && writer.open && rc == ESP_OK) {
        OtaInflate *z = writer.z;
        if (delta && esp_get_free_heap_size() > 104 * 1024)
            z->page = malloc(65536);
#if CONFIG_FASTOTA_FIFO_KIB > 0
        // Leave at least 24 KiB for the BLE stack and the application.
        // Reduce optional prefetch in 16 KiB steps if the heap is fragmented.
        unsigned maximum = (CONFIG_FASTOTA_FIFO_KIB / 16) * 16384;
        // Leave room for the optional 64 KiB delta assembly buffer.
        if (delta && maximum > 65536)
            maximum = 65536;
        for (unsigned cap = maximum; cap > RING; cap -= 16384) {
            if (esp_get_free_heap_size() < cap - RING + 24 * 1024)
                continue;
            z->fifo = malloc(cap - RING);
            if (z->fifo) {
                queue = cap;
                break;
            }
        }
#endif
        z->group = z->page ? 65536 : BLOCK;
        if (use_xz) {
            z->group = XZ_OUTPUT;
            z->page = z->dict;
        } else if (!z->page)
            z->page = delta ? z->fallback : z->dict;
    }
    writer.epoch = epoch;
#ifdef CONFIG_FASTOTA_XZ
    int64_t prepared_at = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(prepared_at);
    uint32_t planned = s.epoch == epoch ? s.preview_size : 0;
#ifdef CONFIG_FASTOTA_RV_BULK
    writer.direct = false;
    writer.scanned = 0;
    writer.scanning = false;
    writer.bound = use_xz && !delta && !s.preauthorized && planned >= 512 * 1024 && s.preview[23] == 1 &&
                   writer.view && !target->encrypted && target->erase_size == BLOCK;
#endif
    portEXIT_CRITICAL(&mux);
    if (rc == ESP_OK && current(epoch))
        rc = prepare_erase(epoch, planned);
#ifdef CONFIG_FASTOTA_RV_BULK
    if (rc == ESP_OK && writer.bound) {
        writer.readback = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
        writer.scanning = psa_hash_setup(&writer.readback, PSA_ALG_SHA_256) == PSA_SUCCESS;
        if (!writer.scanning)
            psa_hash_abort(&writer.readback);
    }
#endif
#endif
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    // Opening the slot or preparing its first erase can span the deadline.
    // Never renew a timed-out PREPARE by granting fresh receive credits.
    expire_locked(now);
    if (s.epoch == epoch) {
        if (rc != ESP_OK)
            fail_locked(ota_error(rc));
        else {
            s.extra = writer.z ? writer.z->fifo : NULL;
            s.rx_size = queue;
            s.rx_origin = 0;
            writer.can_grow = !compressed && s.fast && s.total > 2 * RING &&
                              CONFIG_FASTOTA_FIFO_KIB * 1024 >= 2 * RING;
            // Preauthorization never grants receive credits.
            if (s.state == FASTOTA_PREPARE)
                transition_locked(FASTOTA_RECEIVE, now + 30000000);
        }
    }
    portEXIT_CRITICAL(&mux);
}
#ifdef CONFIG_FASTOTA_XZ
// The final XZ block can require many slow sector erases.
// Group the tail only when at least half of it is dirty and
// every whole sector beyond the image is already erased.
static bool dense_xz_tail(uint32_t offset, uint32_t length) {
    if (!writer.view || !writer.z || !writer.z->xz || offset % 65536 || offset > target->size ||
        target->size - offset < 65536 || length <= offset + 32768)
        return false;
    unsigned sectors = (length - offset + BLOCK - 1) / BLOCK;
    typedef uint32_t word_t __attribute__((may_alias));
    const word_t *words = (const word_t *)(writer.view + offset);
    unsigned dirty = 0;
    for (unsigned i = 0; i < 16; ++i) {
        for (unsigned j = 0; j < BLOCK / 4; ++j) {
            if (words[i * (BLOCK / 4) + j] == UINT32_MAX)
                continue;
            if (i >= sectors)
                return false;
            ++dirty;
            break;
        }
    }
    return dirty >= 8;
}
#endif

// Every transfer starts with esp_ota_begin for the running-slot and
// rollback checks. PE01 validates the decoded header before writing. Resume
// at a verified sector boundary. Never mix sequential and offset writes on a
// handle, and never treat decrypted FF bytes as erased flash.
static esp_err_t program(uint32_t epoch, const uint8_t *data, size_t n) {
    const uint32_t offset = writer.checked;
#ifdef CONFIG_FASTOTA_XZ
    if (writer.planned) {
        if (offset > writer.planned || n > writer.planned - offset ||
            offset > writer.erased_to || n > writer.erased_to - offset)
            return ESP_FAIL;
#ifdef CONFIG_FASTOTA_RV_BULK
        if (writer.direct) {
            if (!writer.bound || target->encrypted || (!offset && (n < HEADER_BYTES || !board_matches(data))))
                return ESP_FAIL;
            return esp_partition_write(target, offset, data, n);
        }
#endif
        return esp_ota_write(writer.handle, data, n);
    }
#endif
    if (!writer.sparse) {
        if (!offset || offset % BLOCK || target->encrypted || target->erase_size != BLOCK)
            return esp_ota_write(writer.handle, data, n);
        esp_err_t rc = esp_ota_abort(writer.handle);
        if (rc != ESP_OK)
            return rc;
        writer.open = false;
        rc = esp_ota_resume(target, 0, offset, &writer.handle);
        if (rc != ESP_OK)
            return rc;
        writer.open = writer.sparse = true;
    }
    // A short raw ACK can split a sector. Its first fragment prepared the
    // entire sector. flush() never lets another fragment cross its end.
    if (offset % BLOCK)
        return n <= BLOCK - offset % BLOCK ? esp_ota_write_with_offset(writer.handle, data, n, offset) : ESP_FAIL;

    if (offset < writer.erased_to && n <= writer.erased_to - offset)
        return esp_ota_write_with_offset(writer.handle, data, n, offset);
    uint32_t changed = 0, erase = 0;
    uint8_t *scratch = ring + RING;
    unsigned pages = (n + BLOCK - 1) / BLOCK;
    for (unsigned i = 0; i < pages; ++i) {
        unsigned pos = i * BLOCK, bytes = n - pos < BLOCK ? n - pos : BLOCK;
        const uint8_t *old = scratch;
#ifdef CONFIG_FASTOTA_XZ
        if (writer.view)
            old = writer.view + offset + pos;
        else
#endif
        if (esp_partition_read(target, offset + pos, scratch, BLOCK) != ESP_OK)
            return ESP_FAIL;
        // Do not skip a raw partial prefix. More bytes may follow, requiring
        // the rest of this sector to be in the erased state.
        if ((bytes == BLOCK || writer.z) && !memcmp(old, data + pos, bytes))
            continue;
        changed |= 1u << i;
        // Both malloc scratch and page-aligned flash mappings are 32-bit aligned.
        typedef uint32_t word_t __attribute__((may_alias));
        const word_t *words = (const word_t *)old;
        for (unsigned j = 0; j < BLOCK / 4; j += 8) {
            uint32_t all = words[j] & words[j+1] & words[j+2] & words[j+3] &
                           words[j+4] & words[j+5] & words[j+6] & words[j+7];
            if (all != UINT32_MAX) {
                erase |= 1u << i;
                break;
            }
        }
    }
    // On XMC one 64 KiB erase is much quicker than 16 sector erases.
    // Keep unchanged sectors intact, including a possibly identical suffix.
    if (!current(epoch))
        return ESP_FAIL;
    // During a full image, erase an aligned 64 KiB group once, as soon
    // as a changed and dirty first sector needs it. The next writes can
    // then run while the controller fills the receive ring. Never erase
    // live suffix data, before approval, or ahead on sparse patches.
    uint32_t full_size = 0;
#ifdef CONFIG_SPI_FLASH_AUTO_SUSPEND
    // A long raw erase can starve GATT on unsuspendable parts. Keep the
    // small-sector path unless the qualified hardware profile is active.
    full_size = writer.raw_size;
#endif
#ifdef CONFIG_FASTOTA_XZ
    if (writer.z && writer.z->xz)
        full_size = writer.z->expected;
#endif
    bool group = full_size >= offset + 65536;
#ifdef CONFIG_FASTOTA_XZ
    if (!group && erase)
        group = dense_xz_tail(offset, full_size);
#endif
    if (erase && !(offset % 65536) && group) {
        if (esp_partition_erase_range(target, offset, 65536) != ESP_OK || !current(epoch))
            return ESP_FAIL;
        writer.erased_to = offset + 65536;
        return esp_ota_write_with_offset(writer.handle, data, n, offset);
    }
    if (n == 65536 && !(offset % 65536) && changed == 0xffff && __builtin_popcount(erase) >= 8) {
        esp_err_t rc = esp_partition_erase_range(target, offset, n);
        if (rc != ESP_OK || !current(epoch))
            return ESP_FAIL;
        return esp_ota_write_with_offset(writer.handle, data, n, offset);
    }
    for (unsigned i = 0; i < pages;) {
        if (!(changed & (1u << i))) {
            ++i;
            continue;
        }
        unsigned start = i * BLOCK;
        do {
            if (!current(epoch))
                return ESP_FAIL;
            if ((erase & (1u << i)) && esp_partition_erase_range(target, offset + i * BLOCK, BLOCK) != ESP_OK)
                return ESP_FAIL;
            ++i;
        } while (i < pages && (changed & (1u << i)));
        if (!current(epoch))
            return ESP_FAIL;
        size_t end = i * BLOCK < n ? i * BLOCK : n;
        esp_err_t rc = esp_ota_write_with_offset(writer.handle, data + start, end - start, offset + start);
        if (rc != ESP_OK)
            return rc;
    }
    return ESP_OK;
}

// The host may fill the other half of the receive ring during I/O. Only
// the poll task owns the scratch page, OTA handle and running SHA context.
static int checked_chunk(uint32_t epoch, const uint8_t *p, size_t n) {
    if (!writer.hashing || !n || n > 65536 || n > target->size - writer.checked)
        return ERR_LENGTH;
    if (!current(epoch))
        return ERR_CANCEL;
    esp_err_t rc = program(epoch, p, n);
    if (rc != ESP_OK)
        return ota_error(rc);
    if (!current(epoch))
        return ERR_CANCEL;
    uint8_t *actual = ring + RING;
    for (size_t i = 0; i < n; i += BLOCK) {
        size_t part = n - i < BLOCK ? n - i : BLOCK;
        const uint8_t *readback = actual;
#ifdef CONFIG_FASTOTA_XZ
        if (writer.view)
            readback = writer.view + writer.checked + i;
        else
#endif
        if (esp_partition_read(target, writer.checked + i, actual, part) != ESP_OK)
            return ERR_FLASH;
        if (memcmp(readback, p + i, part))
            return ERR_FLASH;
        // Both ranges just compared equal. The input stays pinned until ACK
        // and is in DRAM, so SHA can use DMA even when readback is mapped.
        if (psa_hash_update(&writer.hash, p + i, part) != PSA_SUCCESS)
            return ERR_RESOURCE;
    }
#ifdef CONFIG_FASTOTA_RV_BULK
    // IDF verifies the appended SHA-256 before boot selection.
    // Bind that digest to the last 32 bytes of the already compared and
    // hashed stream. The trailer can cross an 8 KiB page boundary.
    if (writer.bound && writer.checked + n > writer.planned - sizeof writer.trailer) {
        uint32_t tail = writer.planned - sizeof writer.trailer;
        uint32_t start = writer.checked > tail ? writer.checked : tail;
        memcpy(writer.trailer + (start - tail), p + (start - writer.checked), writer.checked + n - start);
    }
#endif
    writer.checked += n;
#ifdef CONFIG_FASTOTA_RV_BULK
    // A second, independent SHA-256 from partition reads. The scratch
    // block is outside the live RX ring. Only the poll task uses it.
    while (writer.scanning && writer.scanned + 2 * BLOCK <= writer.checked) {
        if (!current(epoch))
            return ERR_CANCEL;
        if (esp_partition_read(target, writer.scanned, actual, BLOCK) != ESP_OK)
            return ERR_FLASH;
        if (!writer.scanned && !board_matches(actual))
            return ERR_IMAGE;
        if (psa_hash_update(&writer.readback, actual, BLOCK) != PSA_SUCCESS)
            return ERR_RESOURCE;
        writer.scanned += BLOCK;
    }
#endif
    return 0;
}

static int checked_write(uint32_t epoch, const uint8_t *p, size_t n) {
#ifdef CONFIG_FASTOTA_XZ
    // A small patch often changes only the first page of the first erase
    // block. Keep IDF's sequential first write and verify it before resuming
    // at an offset. A dense first block still uses the regular block erase.
    if (!writer.checked && writer.z && writer.z->delta && n == 65536 &&
        !target->encrypted && target->erase_size == BLOCK && writer.view) {
        const uint8_t *old = writer.view;
        unsigned changed = 0;
        for (unsigned i = BLOCK; i < n && changed <= 4; i += BLOCK)
            changed += memcmp(old + i, p + i, BLOCK) != 0;
        if (changed <= 4) {
            int error = checked_chunk(epoch, p, BLOCK);
            return error ? error : checked_chunk(epoch, p + BLOCK, n - BLOCK);
        }
    }
#endif
    return checked_chunk(epoch, p, n);
}

// Raw DEFLATE output already lives in a contiguous sector of the circular
// dictionary. Drain it before the next decoder step can overwrite it. XZ
// already writes into its final page. Only deltas need a separate assembly.
static uint8_t *output_page(OtaInflate *z) {
    return !z->delta && z->group == BLOCK ? z->dict + z->flashed % DICTIONARY : z->page;
}

// DP01 records are <source:u32, count:u16, bytes[count]>. A literal has
// source UINT32_MAX. Otherwise add byte deltas to the active partition.
// DP02 reserves source bit 31 for exact copies without a data field.
// Never modify the DEFLATE dictionary during reconstruction.
static int assemble(uint32_t epoch, OtaInflate *z, uint32_t slice_end) {
    const uint8_t *p = z->dict + z->out_pos;
    size_t n = z->out_left;
    while (n || (z->copy && z->remaining)) {
        if (z->delta && !z->remaining) {
            while (n && z->header_used < sizeof z->header) {
                z->header[z->header_used++] = *p++;
                --n;
            }
            if (z->header_used < sizeof z->header)
                break;
            z->header_used = 0;
            z->source = get32(z->header);
            z->copy = z->compact && z->source != UINT32_MAX && (z->source & 0x80000000U);
            if (z->copy)
                z->source &= 0x7fffffffU;
            z->remaining = z->header[4] | (uint32_t)z->header[5] << 8;
            if (!z->remaining || ++z->records > 8192 || z->remaining > z->expected - z->assembled ||
                (z->source != UINT32_MAX &&
                 (z->source >= base_size || z->remaining > base_size - z->source)))
                return ERR_LENGTH;
            if (!n && !z->copy)
                break;
        }
        size_t pos = z->assembled - z->flashed;
        size_t count = z->group - pos;
        if (!z->copy && count > n)
            count = n;
        if (z->delta && count > z->remaining)
            count = z->remaining;
        if (count > z->expected - z->assembled)
            return ERR_IMAGE;
        uint8_t *page = output_page(z);
        if (z->delta && z->source != UINT32_MAX) {
            if (esp_partition_read(base, z->source, page + pos, count) != ESP_OK)
                return ERR_FLASH;
            if (!z->copy)
                for (size_t i = 0; i < count; ++i)
                    page[pos + i] += p[i];
            z->source += count;
        } else if (page + pos != p) {
            memcpy(page + pos, p, count);
        }
        if (z->delta)
            z->remaining -= count;
        if (z->assembled < HEADER_BYTES && z->assembled + count >= HEADER_BYTES) {
            if (!board_matches(page))
                return ERR_IMAGE;
#ifdef CONFIG_FASTOTA_XZ
            portENTER_CRITICAL(&mux);
            bool match = s.epoch == epoch && (!s.preview_size ||
                         (z->expected == s.preview_size && !memcmp(page, s.preview, HEADER_BYTES)));
            portEXIT_CRITICAL(&mux);
            if (!match)
                return ERR_IMAGE;
#endif
        }
        z->assembled += count;
        if (!z->copy) {
            p += count;
            n -= count;
        }
        if (z->assembled - z->flashed == z->group) {
            int error = checked_write(epoch, page, z->group);
            if (error)
                return error;
            z->flashed += z->group;
            if (z->flashed >= slice_end)
                break;
        }
    }
    z->out_pos = p - z->dict;
    z->out_left = n;
    if (z->ended && !n && !(z->copy && z->remaining)) {
        if (z->remaining || z->header_used || z->assembled != z->expected)
            return ERR_LENGTH;
        if (z->flashed < z->assembled) {
            int error = checked_write(epoch, output_page(z), z->assembled - z->flashed);
            if (error)
                return error;
            z->flashed = z->assembled;
        }
        z->complete = true;
    }
    return 0;
}

// A high-ratio input can expand to the entire slot in a single packet. Keep
// decoder output across polls. Bound each slice so the application can process
// cancellation and the idle task can run, even during a long series of COPYs.
static int expand(uint32_t epoch, uint32_t stop, uint32_t total) {
    OtaInflate *z = writer.z;
    const unsigned prefix = z->delta ? 36 : 4;
    while (z->consumed < prefix && z->consumed < stop) {
        uint32_t offset = z->consumed++;
        uint8_t byte = ring[offset];
        if (offset < 4)
            z->expected |= (uint32_t)byte << (8 * offset);
        else if (byte != identity[offset])
            return ERR_IMAGE;
    }
    if (z->consumed < prefix)
        return 0;
    if (z->expected < MIN_IMAGE || z->expected > target->size)
        return ERR_LENGTH;
    const uint32_t slice_end = z->flashed + (z->group > 32768 ? z->group : 32768);
    for (unsigned steps = 0; steps < 8; ++steps) {
        if (z->out_left || (z->copy && z->remaining) || z->ended) {
            int error = assemble(epoch, z, slice_end);
            if (error || z->complete || z->flashed >= slice_end)
                return error;
        }
        if (z->consumed == stop && stop < total)
            return 0;
        size_t n = stop - z->consumed, room = BLOCK - z->consumed % BLOCK;
        if (n > room)
            n = room;
        const uint8_t *p = rx_at(z->consumed % s.rx_size);
        bool final = z->consumed + n == total;
        size_t in = n, out;
        int rc = decoder_step(z, p, &in, &out, final);
        if (rc < 0 || in > n || (rc && !in && !out) || out > z->expected + 6u * 8192 - z->produced)
            return ERR_IMAGE;
        z->consumed += in;
        if (!rc && z->consumed != total)
            return ERR_LENGTH;
        z->out_pos = 0;
#ifdef CONFIG_FASTOTA_XZ
        if (z->xz)
            z->out_pos = z->assembled - z->flashed;
        else
#endif
            z->out_pos = z->produced % DICTIONARY;
        z->out_left = out;
        z->produced += out;
        z->ended = !rc;
    }
    return 0;
}

// Add a second bank only when the raw writer falls behind. Attach at a
// ring boundary that does not split live data. Neither bank needs a copy
// back to the first one. Low memory keeps the original credit scheme.
static void grow_raw_queue(uint32_t epoch, uint32_t offset, uint32_t stop) {
    uint32_t origin = offset - offset % RING;
    if (stop > origin + RING)
        return;
    writer.can_grow = false;
    if (esp_get_free_heap_size() < RING + 24 * 1024)
        return;
    uint8_t *bank = malloc(RING);
    if (!bank)
        return;
    portENTER_CRITICAL(&mux);
    if (s.epoch == epoch && s.state == FASTOTA_RECEIVE && s.accepted <= origin + RING) {
        s.rx_origin = origin;
        s.extra = writer.spare = bank;
        s.rx_size = 2 * RING;
        bank = NULL;
    }
    portEXIT_CRITICAL(&mux);
    free(bank);
}

static void flush(uint32_t epoch, int64_t now) {
    for (unsigned i = 0; i < 2; ++i) {
        portENTER_CRITICAL(&mux);
        uint32_t offset = s.processed, stop = s.accepted, total = s.total;
        unsigned n = stop - offset, room = BLOCK - offset % BLOCK;
        OtaInflate *z = writer.z;
        bool work = z && !z->complete &&
                    (z->out_left || z->ended || (z->copy && z->remaining) || offset == total);
        bool due = n >= room || stop == total || s.count >= 24 || now - s.last_packet >= 30000 ||
                   (z && (n >= 1440 || now - s.last_packet >= 6000));
        bool receiving = s.epoch == epoch && s.state == FASTOTA_RECEIVE;
        bool send = receiving && (work || (n && due));
#if defined(CONFIG_FASTOTA_RV_BULK) && defined(CONFIG_FASTOTA_BATCH_ACK) && defined(CONFIG_SPI_FLASH_AUTO_SUSPEND)
        // A paired transfer has cleared the installation guard. Once the
        // host has announced RECEIVE, overlap the first erase with the
        // phone's response. Never extend the erase plan on an idle link.
        bool first_erase = receiving && s.paired && !stop && s.announced_at && !s.dirty &&
                           writer.bound && writer.planned && !writer.erased_to;
#else
        const bool first_erase = false;
#endif
        portEXIT_CRITICAL(&mux);
        if (!send && !first_erase)
            return;
#ifdef CONFIG_FASTOTA_XZ
        // expand() can emit at most 32 KiB per poll for full streams.
        // If the decoder has caught up, use the spare airtime to move
        // planned erases forward. Under load keep the 32 KiB safety margin.
        uint32_t runway = 32768;
#if defined(CONFIG_FASTOTA_BATCH_ACK) && defined(CONFIG_SPI_FLASH_AUTO_SUSPEND)
        if (z && z->xz && !z->delta && !work && n <= 2048 && writer.checked >= 65536)
            runway = 160 * 1024;
#ifdef CONFIG_FASTOTA_RV_BULK
        // Advance by at most one block per poll and keep room for a
        // full flight. Small FIFOs keep the standard look-ahead limit.
        if (writer.bound && !work && writer.checked >= 32768 && s.rx_size >= 2 * RING && n <= RING)
            runway = writer.planned;
#endif
#endif
        if (writer.planned && writer.erased_to < writer.planned &&
            writer.erased_to - writer.checked <= runway && erase_next(epoch) != ESP_OK) {
            portENTER_CRITICAL(&mux);
            if (s.epoch == epoch)
                fail_locked(ERR_FLASH);
            portEXIT_CRITICAL(&mux);
            return;
        }
#endif
        if (first_erase)
            return;
        if (writer.can_grow && n >= BLOCK + BLOCK / 2)
            grow_raw_queue(epoch, offset, stop);
        if (n > room)
            n = room;
        int error = z ? expand(epoch, stop, total) :
                        checked_write(epoch, rx_at((offset - s.rx_origin) % s.rx_size), n);
        portENTER_CRITICAL(&mux);
        if (s.epoch == epoch) {
            if (error) {
                fail_locked(error);
            } else {
                s.processed = z ? z->consumed : offset + n;
                uint32_t ack = s.processed;
                if (z && !z->complete) {
                    // Only advertise bytes already accepted into the staging
                    // FIFO. Reserve a full flight, and never ACK the last byte
                    // before the reconstructed image is checked on flash.
                    ack += s.rx_size - RING;
                    if (ack > s.accepted)
                        ack = s.accepted;
                    if (ack >= total)
                        ack = total - 1;
                }
                acknowledge_locked(ack);
#ifdef CONFIG_FASTOTA_RV_BULK
                if (s.finish_pending && s.written == total && z && z->complete) {
                    s.finish_pending = false;
                    transition_locked(FASTOTA_VERIFY, now + 30000000);
                }
#endif
            }
        }
        portEXIT_CRITICAL(&mux);
        if (z || error)
            return;
    }
}

/* Hash exactly the bytes read back from the inactive slot, including the
 * appended ESP image hash. VERIFY has exclusive use of the receive ring. */
static int check_flash(uint32_t epoch, uint32_t total, const uint8_t expected[32]) {
    psa_hash_operation_t local = PSA_HASH_OPERATION_INIT;
    psa_hash_operation_t *hash = &local;
    uint32_t start = 0;
#ifdef CONFIG_FASTOTA_RV_BULK
    if (writer.scanning && writer.scanned <= total && writer.bound && total == writer.planned &&
        !esp_cpu_dbgr_is_attached()) {
        hash = &writer.readback;
        start = writer.scanned;
    }
#endif
    uint8_t digest[32];
    size_t len = 0;
    int error = ERR_RESOURCE;
    if (hash == &local && psa_hash_setup(hash, PSA_ALG_SHA_256) != PSA_SUCCESS)
        goto done;
    for (uint32_t offset = start; offset < total; offset += RING) {
        if (!current(epoch)) {
            error = ERR_CANCEL;
            goto done;
        }
        unsigned n = total - offset < RING ? total - offset : RING;
        if (esp_partition_read(target, offset, ring, n) != ESP_OK) {
            error = ERR_FLASH;
            goto done;
        }
        if (!offset && !board_matches(ring)) {
            error = ERR_IMAGE;
            goto done;
        }
        if (psa_hash_update(hash, ring, n) != PSA_SUCCESS)
            goto done;
    }
    if (psa_hash_finish(hash, digest, sizeof digest, &len) == PSA_SUCCESS && len == sizeof digest)
        error = memcmp(digest, expected, sizeof digest) ? ERR_SHA : 0;
done:
    psa_hash_abort(&local);
    return error;
}
static void stop_readback(void) {
#ifdef CONFIG_FASTOTA_RV_BULK
    if (writer.scanning) {
        psa_hash_abort(&writer.readback);
        writer.scanning = false;
    }
#endif
}

static void release_buffers(void) {
#ifdef CONFIG_FASTOTA_XZ
    if (writer.view)
        esp_partition_munmap(writer.mapping);
    writer.view = NULL;
#endif
    decoder_free(writer.z);
    writer.z = NULL;
    free(writer.spare);
    writer.spare = NULL;
}

static void verify(uint32_t epoch) {
    uint8_t expected[32];
    portENTER_CRITICAL(&mux);
    uint32_t total = writer.z ? writer.z->flashed : s.total;
    memcpy(expected, s.digest, sizeof expected);
    portEXIT_CRITICAL(&mux);
    release_buffers();
    uint8_t digest[32];
    size_t length = 0;
    int error = ERR_RESOURCE;
    if (writer.hashing && writer.checked == total &&
        psa_hash_finish(&writer.hash, digest, sizeof digest, &length) == PSA_SUCCESS && length == sizeof digest)
        error = memcmp(expected, digest, sizeof digest) ? ERR_SHA : 0;
    psa_hash_abort(&writer.hash);
    writer.hashing = false;
    // Finish the independent readback before IDF validation and selection.
    if (!error)
        error = check_flash(epoch, total, expected);
    stop_readback();
    if (!error && current(epoch)) {
        esp_err_t rc = ESP_OK;
#ifdef CONFIG_FASTOTA_RV_BULK
        if (writer.direct) {
            if (!writer.bound || writer.open || total != writer.planned || esp_cpu_dbgr_is_attached())
                rc = ESP_ERR_OTA_VALIDATE_FAILED;
        } else
#endif
        {
            rc = esp_ota_end(writer.handle);
            writer.open = false; /* esp_ota_end consumes the handle even on failure. */
        }
        if (rc != ESP_OK) {
            error = ota_error(rc);
        } else {
            /* IDF validates against the whole slot. Reject trailing bytes and
             * truncated transfers that could otherwise reuse an old suffix. */
            esp_partition_pos_t part = {.offset = target->address, .size = target->size};
            esp_image_metadata_t metadata;
            if (esp_image_get_metadata(&part, &metadata) != ESP_OK || metadata.image_len != total)
                error = ERR_IMAGE;
#ifdef CONFIG_FASTOTA_RV_BULK
            else if (writer.bound && (!metadata.image.hash_appended ||
                     memcmp(metadata.image_digest, writer.trailer, sizeof writer.trailer)))
                error = ERR_SHA;
#endif
        }
    }

    if (!error && current(epoch))
        error = guard_error(FASTOTA_ACTIVATE);

    /* Cancellation/disconnect wins through validation. The single synchronous
     * SDK operation that selects the boot slot cannot be interrupted halfway. */
    int64_t validated_at = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(validated_at);
    if (epoch != s.epoch || error) {
        if (epoch == s.epoch)
            fail_locked(error);
        portEXIT_CRITICAL(&mux);
        return;
    }
    s.committing = true;
    portEXIT_CRITICAL(&mux);
    esp_err_t selection = esp_ota_set_boot_partition(target);
    bool selected = selection == ESP_OK && esp_ota_get_boot_partition() == target;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    s.committing = false;
    if (selected)
        transition_locked(FASTOTA_READY, now + 8000000);
    else
        fail_locked(selection == ESP_ERR_OTA_VALIDATE_FAILED ? ERR_IMAGE : ERR_BOOT);
    portEXIT_CRITICAL(&mux);
}
static void retire_stale_writer(void) {
    if ((writer.open || writer.z || writer.hashing || writer.spare) && !current(writer.epoch)) {
        stop_readback();
        if (writer.hashing) {
            psa_hash_abort(&writer.hash);
            writer.hashing = false;
        }
        if (writer.open)
            esp_ota_abort(writer.handle);
        release_buffers();
        writer.open = false;
    }
}
void fastota_poll(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(now);
    uint32_t epoch = s.epoch;
    uint8_t state = s.state;
    uint32_t total = s.total;
    bool compressed = s.compressed, delta = s.delta, compact = s.compact, use_xz = s.xz;
#ifdef CONFIG_FASTOTA_XZ
    bool preauthorized = s.preauthorized;
#endif
    uint32_t restart = state == FASTOTA_READY && !s.reboot_held && now >= s.deadline
                           ? s.guard_token : 0;
    portEXIT_CRITICAL(&mux);
    if (restart) {
        uint8_t error = guard_error(FASTOTA_REBOOT);
        portENTER_CRITICAL(&mux);
        // Revoke may have won while the guard read its snapshot. Once the
        // token is consumed here, the reset decision is no longer revocable.
        bool live = restart == s.guard_token;
        if (live)
            s.guard_token = error ? restart : 0;
        if (live && error)
            s.deadline = now + 1000000;
        portEXIT_CRITICAL(&mux);
        if (live && !error)
            esp_restart();
        return;
    }
    retire_stale_writer();
    if (!current(epoch))
        return;
    bool installing = state == FASTOTA_PREPARE;
#ifdef CONFIG_FASTOTA_XZ
    // A separate authorization may begin erasing before approval. Check
    // both before the first erase and when granting receive credits later.
    installing |= preauthorized && state == FASTOTA_CONFIRM && !writer.open;
#endif
    if (installing) {
        uint8_t error = guard_error(FASTOTA_INSTALL);
        int64_t checked_at = esp_timer_get_time();
        portENTER_CRITICAL(&mux);
        expire_locked(checked_at);
        if (s.epoch == epoch && error)
            fail_locked(error);
        bool allowed = s.epoch == epoch;
        portEXIT_CRITICAL(&mux);
        if (!allowed) {
            retire_stale_writer();
            return;
        }
    }
#ifdef CONFIG_FASTOTA_XZ
    if (preauthorized && state == FASTOTA_CONFIRM) {
        if (!writer.open)
            prepare(epoch, compressed, delta, compact, use_xz);
        else if (writer.erased_to < writer.planned && erase_next(epoch) != ESP_OK) {
            portENTER_CRITICAL(&mux);
            if (s.epoch == epoch)
                fail_locked(ERR_FLASH);
            portEXIT_CRITICAL(&mux);
        }
    } else if (preauthorized && state == FASTOTA_PREPARE && writer.open && writer.epoch == epoch) {
        portENTER_CRITICAL(&mux);
        if (s.epoch == epoch && s.state == FASTOTA_PREPARE)
            transition_locked(FASTOTA_RECEIVE, now + 30000000);
        portEXIT_CRITICAL(&mux);
    } else
#endif
    if (state == FASTOTA_PREPARE) {
        writer.raw_size = compressed ? 0 : total;
        prepare(epoch, compressed, delta, compact, use_xz);
    } else if (state == FASTOTA_RECEIVE)
        flush(epoch, now);
    else if (state == FASTOTA_VERIFY)
        verify(epoch);
    retire_stale_writer();
}

#ifndef CONFIG_FASTOTA_DEDICATED
// Keep the two-word request in RTC RAM. Binding it to the running slot
// prevents a rollback or a new trial from inheriting another app's request.
static RTC_NOINIT_ATTR volatile uint32_t request[2];
static uint32_t entry_token(void) {
    if (xPortInIsrContext())
        return 0;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (ring && !listening)
#else
    if (ring)
#endif
        return 0;
    const esp_partition_t *app = esp_ota_get_running_partition();
    if (!app || (!valid_slot(app, 0) && !valid_slot(app, 1)) || app != esp_ota_get_boot_partition())
        return 0;
    esp_ota_img_states_t state;
    esp_err_t rc = esp_ota_get_state_partition(app, &state);
    // A factory installation may boot ota_0 with blank otadata.
    if (rc == ESP_OK ? (state != ESP_OTA_IMG_VALID && state != ESP_OTA_IMG_UNDEFINED)
                     : (rc != ESP_ERR_NOT_FOUND || app->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0))
        return 0;
    return 0x46424c32u ^ app->address;
}

bool fastota_enter_fbl(void) {
    uint32_t token = entry_token();
    if (!token)
        return false;
    portENTER_CRITICAL(&mux);
    bool local = !s.guard_token;
    if (local)
        renew_guard_locked();
    uint32_t permit = s.guard_token;
    portEXIT_CRITICAL(&mux);
    uint8_t error = guard_error(FASTOTA_ENTER);
    portENTER_CRITICAL(&mux);
    bool live = permit == s.guard_token;
    if (live && (local || !error))
        s.guard_token = 0;
    portEXIT_CRITICAL(&mux);
    if (!live || error)
        return false;
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    memset(&saved_ticket, 0, sizeof saved_ticket);
#endif
    request[0] = token;
    request[1] = ~token;
    esp_restart();
    return true; // Only a host test double returns from esp_restart().
}

bool fastota_take_request(void) {
    uint32_t token = request[0], check = request[1];
    request[0] = request[1] = 0;
    bool valid = token && check == ~token && esp_reset_reason() == ESP_RST_SW && token == entry_token();
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    grant = saved_ticket;
    memset(&saved_ticket, 0, sizeof saved_ticket);
    bool authorized = valid && ticket_valid(&grant);
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    grant_active = authorized;
    if (grant_active) {
        grant_deadline = now + 90000000;
        renew_guard_locked();
    }
    portEXIT_CRITICAL(&mux);
#endif
    return valid;
}
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
bool fastota_start_listener(void) {
    if (!entry_token() || ring) return false;
    listening = true;
    if (fastota_start()) return true;
    listening = false;
    return false;
}

void fastota_poll_listener(void) {
    static int64_t restart_at;
    static uint32_t restart_epoch;
    if (!listening) return;
    int64_t now = esp_timer_get_time();
    if (restart_at) {
        if (now < restart_at) return;
        // The ATT response has had time to leave. Do not arm the RTC request
        // until we have checked the live connection and current product state.
        int64_t due = restart_at;
        restart_at = 0;
        portENTER_CRITICAL(&mux);
        bool live = s.epoch == restart_epoch && s.conn != BLE_HS_CONN_HANDLE_NONE;
        portEXIT_CRITICAL(&mux);
        if (!live) return;
        uint32_t token = entry_token();
        uint8_t error = now - due >= 5000000 ? ERR_CANCEL : !token ? ERR_BOOT : guard_error(FASTOTA_ENTER);
        if (!error && esp_timer_get_time() - due >= 5000000)
            error = ERR_CANCEL;
        bool restart = false;
        portENTER_CRITICAL(&mux);
        if (s.epoch == restart_epoch && s.conn != BLE_HS_CONN_HANDLE_NONE) {
            if (error) {
                fail_locked(error);
            } else {
                s.guard_token = 0;
                saved_ticket = pending_ticket;
                request[0] = token;
                request[1] = ~token;
                restart = true;
            }
        }
        portEXIT_CRITICAL(&mux);
        if (restart) esp_restart();
        return;
    }
    EntryTicket candidate;
    portENTER_CRITICAL(&mux);
    bool ready = collected == 6 && now < frame_deadline;
    uint32_t epoch = s.epoch;
    if (ready) {
        candidate = pending_ticket;
        collected = 7;
    }
    portEXIT_CRITICAL(&mux);
    if (!ready || !ticket_valid(&candidate)) return;
    restart_epoch = epoch;
    restart_at = now + 300000;
}
#endif
#else
bool fastota_enter_fbl(void) { return false; }
bool fastota_take_request(void) { return false; }
#endif

void fastota_request_restart(void) { (void)fastota_enter_fbl(); }
