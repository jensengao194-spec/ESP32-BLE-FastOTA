#include "fastota.h"
#include "ota_fixture.h"
#include "../../firmware/main/fbl_command.h"
#include <stdio.h>
#include <zlib.h>

/* Drive the registered service through its GATT and GAP callbacks, not private
 * state. Flash/PSA and the application task remain separate from those calls. */
enum { SIZE = 0x1f0000, CONN = 7, STATUS_HANDLE = 52, CONTROL = 0, DATA, STATUS };
static esp_partition_t slots[] = {
    {ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, 0x10000, SIZE, 4096, false},
    {ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, 0x200000, SIZE, 4096, false}
};
static esp_partition_t otadata = {ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x3f0000, 0x2000, 4096, false};
static uint8_t image[SIZE], flash[SIZE], digest[32], notice[20];
static int64_t clock_us;
size_t test_hash_bytes;
static unsigned running, boot, used, begins, writes, aborts, ends, selections, restarts, notifications;
static unsigned programmed, erased, grouped_edges;
static bool prepared;
#ifdef CONFIG_FASTOTA_RV_BULK
uint32_t test_flash_id = 0x464016;
#endif
static bool bulk_image, reject_at_select;
static unsigned direct_writes;
static bool direct_expected(void) {
#if defined(CONFIG_SECURE_BOOT) || defined(CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT) || \
    defined(CONFIG_SECURE_FLASH_ENC_ENABLED) || defined(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK)
    return false;
#else
    return bulk_image && !getenv("TEST_DEBUGGER");
#endif
}
static unsigned bulk_reads;
static bool mapped, sparse, open_handle, in_callback, busy, no_buffer;
static enum {
    OK, BAD_BEGIN, BAD_WRITE, CORRUPT_WRITE, BAD_READ, BAD_END, BAD_LENGTH, BAD_BOOT, BAD_READBACK,
    BAD_MAP, BAD_RESUME, BAD_OFFSET, BAD_ERASE, DROP_ERASE, CORRUPT_OFFSET,
    DROP_BEGIN, DROP_WRITE, DROP_READ, DROP_END, RECONNECT_WRITE,
    REVOKE_SELECT, REVOKE_BAD_SELECT, SLOW_BEGIN
} fault;
static const struct ble_gatt_chr_def *chars;
static GapCallback gap;
static void (*host_step)(struct ble_npl_event *);
struct HostConfig ble_hs_cfg;

static uint32_t u32(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, sizeof value);
    return value; /* little-endian host */
}
static void sha(const uint8_t *bytes, unsigned n, uint8_t *out) {
    psa_hash_operation_t h = PSA_HASH_OPERATION_INIT;
    size_t len;
    assert(!psa_hash_setup(&h, PSA_ALG_SHA_256));
    assert(!psa_hash_update(&h, bytes, n));
    assert(!psa_hash_finish(&h, out, 32, &len) && len == 32);
    psa_hash_abort(&h);
}
static void check_uuid(const ble_uuid_t *uuid, unsigned id) {
    uint8_t expected[] = {0x5d, 0xb4, 0x32, 0x76, 0x52, 0x6c, 0xf4, 0xb1,
                          0x46, 0x4d, 0xdc, 0x29, id, 0x00, 0xb1, 0xfb};
    assert(uuid && uuid->bits == 128 && !memcmp(((const ble_uuid128_t *)uuid)->value, expected, 16));
}
int ble_gatts_add_svcs(const struct ble_gatt_svc_def *svc) {
    assert(svc[0].type == BLE_GATT_SVC_TYPE_PRIMARY && !svc[1].uuid);
    check_uuid(svc[0].uuid, 1);
    chars = svc[0].characteristics;
    for (unsigned i = 0; i < 3; ++i)
        check_uuid(chars[i].uuid, i + 2);
    assert(chars[CONTROL].flags == BLE_GATT_CHR_F_WRITE && chars[DATA].flags == (BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE));
    assert(chars[STATUS].flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY));
    check_uuid(chars[3].uuid, 5);
    check_uuid(chars[4].uuid, 6);
    check_uuid(chars[5].uuid, 9);
    check_uuid(chars[6].uuid, 10);
    check_uuid(chars[7].uuid, 11);
#ifdef CONFIG_FASTOTA_XZ
    check_uuid(chars[8].uuid, 14);
    check_uuid(chars[9].uuid, 15);
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    check_uuid(chars[10].uuid, 16);
    assert(!chars[11].uuid);
#elif defined(CONFIG_FASTOTA_RV_BULK)
    check_uuid(chars[10].uuid, 17);
    check_uuid(chars[11].uuid, 19);
    check_uuid(chars[12].uuid, 20);
    assert(chars[11].flags == BLE_GATT_CHR_F_READ && chars[12].flags == BLE_GATT_CHR_F_READ && !chars[13].uuid);
#else
    assert(!chars[10].uuid);
#endif
#else
    assert(!chars[8].uuid);
#endif
    assert(chars[3].flags == BLE_GATT_CHR_F_READ);
    *chars[STATUS].val_handle = STATUS_HANDLE;
    return 0;
}
int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *a) {
    assert(a->num_uuids128 == 1 && a->uuids128_is_complete);
    check_uuid(&a->uuids128->u, 1);
    return 0;
}
int ble_gap_adv_rsp_set_fields(const struct ble_hs_adv_fields *a) {
    assert(a->name_is_complete && a->name_len == sizeof EXPECT_NAME - 1 &&
           !memcmp(a->name, EXPECT_NAME, sizeof EXPECT_NAME - 1));
    return 0;
}
static unsigned terminations;
int ble_gap_terminate(uint16_t handle, uint8_t reason) {
    assert(handle == CONN && reason == BLE_ERR_REM_USER_CONN_TERM && boot != running);
    ++terminations;
    return 0;
}
int ble_gap_adv_start(uint8_t type, void *peer, int dur, const struct ble_gap_adv_params *p,
                      GapCallback cb, void *arg) {
    assert(!type && !peer && dur == BLE_HS_FOREVER && p->conn_mode == BLE_GAP_CONN_MODE_UND && !arg);
    assert(p->itvl_min == 32 && p->itvl_max == 32);
    gap = cb;
    return 0;
}
int ble_npl_callout_init(struct ble_npl_callout *t, void *q, void (*fn)(struct ble_npl_event *), void *arg) {
    assert(!q && !arg);
    host_step = t->run = fn;
    return 0;
}
int ble_gap_set_data_len(uint16_t c, uint16_t octets, uint16_t time) {
    assert(c == CONN && octets == 251 && time == 2120);
    return -1; /* Unsupported link optimizations must not stop the service. */
}
int ble_gap_set_prefered_le_phy(uint16_t c, uint8_t tx, uint8_t rx, uint16_t opt) {
    assert(c == CONN && tx == 2 && rx == 2 && !opt);
    return -1;
}
int ble_gap_update_params(uint16_t c, const struct ble_gap_upd_params *p) {
    assert(c == CONN && p->itvl_min == 12 && p->itvl_max == 12 && p->supervision_timeout == 400);
    return -1;
}
struct os_mbuf *ble_hs_mbuf_from_flat(const void *p, size_t n) {
    static struct os_mbuf om;
    if (no_buffer)
        return NULL;
    om.len = 0;
    os_mbuf_append(&om, p, n);
    return &om;
}
int ble_gatts_notify_custom(uint16_t c, uint16_t attr, struct os_mbuf *om) {
    assert(c == CONN && attr == STATUS_HANDLE && om->len == sizeof notice);
    if (busy)
        return -1;
    ++notifications;
    memcpy(notice, om->data, sizeof notice);
    return 0;
}
static void event(struct ble_gap_event ev) {
    in_callback = true;
    assert(!gap(&ev, NULL));
    in_callback = false;
}
static void disconnect(void) {
    event((struct ble_gap_event){.type = BLE_GAP_EVENT_DISCONNECT, .disconnect.conn.conn_handle = CONN});
}
static void subscribe(bool enable) {
    event((struct ble_gap_event){.type = BLE_GAP_EVENT_SUBSCRIBE, .subscribe = {CONN, STATUS_HANDLE, enable}});
}
static void mtu(unsigned value) {
    event((struct ble_gap_event){.type = BLE_GAP_EVENT_MTU, .mtu = {CONN, BLE_L2CAP_CID_ATT, value}});
}
static void connect_peer(void) {
    event((struct ble_gap_event){.type = BLE_GAP_EVENT_CONNECT, .connect.conn_handle = CONN});
    subscribe(true);
    mtu(247);
}

int64_t esp_timer_get_time(void) { return clock_us; }
static bool entry_test, isr;
static int reset_reason, state_rc;
static esp_ota_img_states_t app_state = ESP_OTA_IMG_VALID;
int esp_reset_reason(void) { return reset_reason; }
int xPortInIsrContext(void) { return isr; }
int esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *state) {
    assert(!isr && p == &slots[running]);
    *state = app_state;
    return state_rc;
}
void esp_restart(void) {
    assert(!in_callback && !isr && (entry_test ? boot == running : boot != running));
    ++restarts;
}

static void test_entry(void) {
    uint8_t matched = 0;
    unsigned commands = 0;
    const char input[] = "fbl\r\nxfbl\nfbl!\nFBLo\n\nfbl\nf\0bl\nfbl\rfbl";
    for (size_t i = 0; i < sizeof input - 1; ++i)
        commands += fbl_command_byte(&matched, input[i]);
    assert(commands == 3 && matched == 3);
    for (int i = 0; i < 1024; ++i)
        assert(!fbl_command_byte(&matched, 'f'));
    assert(!fbl_command_byte(&matched, '\n'));

    entry_test = true;
    reset_reason = ESP_RST_SW;
    assert(!fastota_take_request());
    isr = true;
    assert(!fastota_enter_fbl());
    isr = false;
    boot ^= 1;
    assert(!fastota_enter_fbl());
    boot = running;
    state_rc = ESP_FAIL;
    assert(!fastota_enter_fbl());
    state_rc = ESP_OK;
    for (int state = ESP_OTA_IMG_NEW; state <= ESP_OTA_IMG_ABORTED; ++state) {
        if (state == ESP_OTA_IMG_VALID)
            continue;
        app_state = state;
        assert(!fastota_enter_fbl() && !fastota_take_request());
    }
    assert(!restarts);
    app_state = ESP_OTA_IMG_VALID;
    assert(fastota_enter_fbl() && restarts == 1);
    assert(fastota_take_request() && !fastota_take_request());
    fastota_request_restart();
    assert(restarts == 2 && fastota_take_request() && !fastota_take_request());
    state_rc = ESP_ERR_NOT_FOUND;
    assert(fastota_enter_fbl() == (running == 0));
    assert(fastota_take_request() == (running == 0));
    state_rc = ESP_OK;
    assert(fastota_enter_fbl());
    running ^= 1;
    boot = running;
    assert(!fastota_take_request());
    running ^= 1;
    boot = running;
    assert(!fastota_take_request());
    assert(fastota_enter_fbl());
    app_state = ESP_OTA_IMG_PENDING_VERIFY;
    assert(!fastota_take_request());
    app_state = ESP_OTA_IMG_VALID;
    assert(!fastota_take_request());
    const int resets[] = {ESP_RST_POWERON, ESP_RST_WDT, ESP_RST_PANIC, ESP_RST_BROWNOUT, ESP_RST_EXT};
    for (unsigned i = 0; i < sizeof resets / sizeof *resets; ++i) {
        assert(fastota_enter_fbl());
        reset_reason = resets[i];
        assert(!fastota_take_request());
        reset_reason = ESP_RST_SW;
        assert(!fastota_take_request());
    }
    assert(!begins && !writes && !selections);
    restarts = 0;
    entry_test = false;
}
const esp_partition_t *esp_ota_get_running_partition(void) { return &slots[running]; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return &slots[boot]; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p) {
    assert(p == &slots[running]);
    return &slots[1 - running];
}
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label) {
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_OTA && !label);
    return &otadata;
}
int esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h) {
    assert(!in_callback && !open_handle && p == &slots[1 - running] && size == OTA_WITH_SEQUENTIAL_WRITES);
    if (fault == BAD_BEGIN)
        return ESP_ERR_NO_MEM;
    if (fault == SLOW_BEGIN)
        clock_us += 30000000;
    *h = ++begins;
    used = 0;
    prepared = false;
    sparse = false;
    open_handle = true;
    if (fault == DROP_BEGIN)
        disconnect();
    return 0;
}
int esp_ota_write(esp_ota_handle_t h, const void *p, size_t n) {
    assert(!in_callback && open_handle && (!sparse || prepared) && h == begins && n && n <= 65536 && used + n <= SIZE);
    if (fault == BAD_WRITE)
        return ESP_FAIL;
    if (fault == DROP_WRITE || fault == RECONNECT_WRITE)
        disconnect();
    if (fault == RECONNECT_WRITE)
        connect_peer();
    ++writes;
    if (prepared)
        for (size_t i = 0; i < n; ++i) assert(flash[used+i] == 0xff);
    memcpy(flash + used, p, n);
    if (fault == CORRUPT_WRITE) flash[used] ^= 1;
    used += n;
    return 0;
}
int esp_ota_resume(const esp_partition_t *p, size_t erase, size_t off, esp_ota_handle_t *h) {
    assert(!in_callback && !open_handle && p == &slots[1 - running] && !erase && !p->encrypted);
    assert(!(off % 4096) && off == used);
    prepared = !off;
    if (fault == BAD_RESUME)
        return ESP_ERR_NO_MEM;
    *h = ++begins;
    open_handle = sparse = true;
    return ESP_OK;
}
int esp_partition_write(const esp_partition_t *p, size_t off, const void *data, size_t n) {
    assert(!in_callback && !open_handle && direct_expected() && begins == aborts);
    assert(p == &slots[1 - running] && !p->encrypted && mapped && n && off == used && used + n <= SIZE);
    for (size_t i = 0; i < n; i++) assert(flash[off + i] == 0xff);
    if (fault == BAD_WRITE) return ESP_FAIL;
    if (fault == DROP_WRITE) disconnect();
    ++direct_writes;
    memcpy(flash + off, data, n);
    if (fault == CORRUPT_WRITE) flash[off] ^= 1;
    used += n;
    return ESP_OK;
}
int esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n) {
    assert(!in_callback && p == &slots[1 - running]);
    assert(direct_expected() ? !open_handle && begins == aborts : open_handle && sparse);
    assert(!(off % 4096) && !(n % 4096) && n && off + n <= SIZE);
    if (fault == BAD_ERASE)
        return ESP_FAIL;
    if (fault == DROP_ERASE)
        disconnect();
    memset(flash + off, 0xff, n);
    erased += n;
    if (n == 65536 && (off == 0 || off == 65536)) grouped_edges |= off ? 2 : 1;
    return ESP_OK;
}
int esp_ota_write_with_offset(esp_ota_handle_t h, const void *p, size_t n, uint32_t off) {
    assert(!in_callback && open_handle && sparse && h == begins && n && off + n <= SIZE);
    if (fault == BAD_OFFSET)
        return ESP_FAIL;
    for (unsigned i = 0; i < n; ++i)
        assert(flash[off + i] == 0xff);
    memcpy(flash + off, p, n);
    if (fault == CORRUPT_OFFSET)
        flash[off] ^= 1;
    if (used < off + n)
        used = off + n;
    ++writes;
    programmed += n;
    return ESP_OK;
}
int esp_ota_abort(esp_ota_handle_t h) {
    assert(!in_callback && open_handle && h == begins);
    open_handle = false;
    ++aborts;
    return 0;
}
int esp_ota_end(esp_ota_handle_t h) {
    assert(!in_callback && open_handle && h == begins);
    ++ends;
    open_handle = false;
    if (bulk_image && flash[23]) {
        uint8_t actual[32];
        assert(used >= 32);
        sha(flash, used - 32, actual);
        if (memcmp(actual, flash + used - 32, 32))
            return ESP_ERR_OTA_VALIDATE_FAILED;
    }
    if (fault == DROP_END)
        disconnect();
    return fault == BAD_END ? ESP_ERR_OTA_VALIDATE_FAILED : ESP_OK;
}
int esp_partition_get_sha256(const esp_partition_t *p, uint8_t *out) {
    assert(p == &slots[running]);
    memset(out, 0xab, 32);
    return ESP_OK;
}
int esp_partition_mmap(const esp_partition_t *p, size_t off, size_t size, int kind, const void **ptr,
                       esp_partition_mmap_handle_t *map) {
    assert(!in_callback && !mapped && p == &slots[1 - running] && !off && size == SIZE && !kind);
    if (fault == BAD_MAP || getenv("TEST_NO_MAP"))
        return ESP_ERR_NO_MEM;
    *ptr = flash;
    *map = 1234;
    mapped = true;
    return ESP_OK;
}
void esp_partition_munmap(esp_partition_mmap_handle_t map) {
    assert(mapped && !in_callback && map == 1234);
    mapped = false;
}
int esp_partition_read(const esp_partition_t *p, size_t off, void *data, size_t n) {
    if (p == &slots[running]) {
        assert(!in_callback && off + n <= SIZE);
        memset(data, 0x5a, n);
        return ESP_OK;
    }
    assert(!in_callback && p == &slots[1 - running] && off + n <= SIZE);
    // Offset mode may inspect an old sector before programming. A full
    // read of an identical sector advances the simulated image extent.
    if (sparse && off <= used && used < off + n && !memcmp(flash + off, image + off, n))
        used = off + n;
    if (fault == DROP_READ)
        disconnect();
    if (fault == BAD_READ)
        return ESP_FAIL;
    if (bulk_image) bulk_reads += n;
    memcpy(data, flash + off, n);
    return 0;
}
int esp_image_get_metadata(const esp_partition_pos_t *pos, esp_image_metadata_t *meta) {
    if (pos->offset == slots[running].address) {
        meta->image_len = SIZE;
        return ESP_OK;
    }
    assert(pos->offset == slots[1 - running].address && pos->size == SIZE);
    meta->image_len = used - (fault == BAD_LENGTH);
    if (bulk_image) {
        meta->image.hash_appended = flash[23];
        memcpy(meta->image_digest, flash + used - 32, 32);
    }
    return ESP_OK;
}
int esp_ota_set_boot_partition(const esp_partition_t *p) {
    assert(!in_callback && !open_handle && p == &slots[1 - running]);
    // IDF verifies the image before changing otadata, even on direct writes.
    if (bulk_image) {
        uint8_t actual[32];
        assert(used >= 32 && flash[23] == 1);
        sha(flash, used - 32, actual);
        if (reject_at_select || memcmp(actual, flash + used - 32, 32))
            return ESP_ERR_OTA_VALIDATE_FAILED;
    }
    ++selections;
    if (fault == REVOKE_SELECT || fault == REVOKE_BAD_SELECT) {
        assert(fastota_revoke(fastota_guard_token(), FASTOTA_DENY_POWER));
        assert(!fastota_resume_reboot(fastota_guard_token())); /* not READY yet */
    }
    if (fault == BAD_BOOT || fault == REVOKE_BAD_SELECT)
        return ESP_FAIL;
    if (fault != BAD_READBACK)
        boot = 1 - running;
    return ESP_OK;
}

static int access_chr(unsigned ch, unsigned conn, struct os_mbuf *om) {
    // Fragment both prefixes and payloads. Vary split points independently
    // of the receiver ring boundaries, including an empty leading mbuf.
    static unsigned split_at;
    struct os_mbuf head, tail;
    if (ch < STATUS && om && !om->declared && om->len && getenv("TEST_MBUF_CHAIN")) {
        unsigned split = split_at++ % om->len;
        head = (struct os_mbuf){.len = split, .declared = om->len, .next = &tail};
        tail = (struct os_mbuf){.len = om->len - split};
        memcpy(head.data, om->data, split);
        memcpy(tail.data, om->data + split, tail.len);
        om = &head;
    }
    struct ble_gatt_access_ctxt ctx = {
        .op = ch >= STATUS ? BLE_GATT_ACCESS_OP_READ_CHR : BLE_GATT_ACCESS_OP_WRITE_CHR, .om = om};
    in_callback = true;
    int rc = chars[ch].access_cb(conn, STATUS_HANDLE + ch - STATUS, &ctx, chars[ch].arg);
    in_callback = false;
    return rc;
}
static bool fast_vector;
static uint32_t check_status(unsigned state, unsigned error) {
    struct os_mbuf om = {0};
    assert(!access_chr(STATUS, CONN, &om) && om.len == 20);
    const uint8_t *b = om.data;
    if (b[1] != state || b[2] != error)
        fprintf(stderr, "expected state %u/%u, got %u/%u\n", state, error, b[1], b[2]);
    unsigned window = (fast_vector && state != FASTOTA_IDLE) || (state == FASTOTA_ERROR && getenv("TEST_FT01")) ? 64 : 32;
    assert(b[0] == 1 && b[1] == state && b[2] == error && b[3] == window);
    assert(u32(b + 4) <= u32(b + 8) && u32(b + 12) == SIZE && b[18] == running && b[19] == EXPECT_BOARD);
    return u32(b + 4);
}
static int command(uint8_t id) {
    struct os_mbuf om = {.len = 1, .data = {id}};
    return access_chr(CONTROL, CONN, &om);
}
static int first_header(uint32_t size) {
    struct os_mbuf om = {.len = 20, .data = {1}};
    memcpy(om.data + 1, &size, 4);
    memcpy(om.data + 5, digest, 15);
    return access_chr(CONTROL, CONN, &om);
}
static void headers(unsigned size) {
    sha(image, size, digest);
    assert(!first_header(size));
    check_status(FASTOTA_HEADER, 0);
    struct os_mbuf second = {.len = 18, .data = {2}};
    memcpy(second.data + 1, digest + 15, 17);
    assert(!access_chr(CONTROL, CONN, &second));
    check_status(FASTOTA_CONFIRM, 0);
}
static void approve(void) {
    uint8_t b[20], shown[32];
    fastota_snapshot(b, shown);
    assert(b[1] == FASTOTA_CONFIRM && !memcmp(shown, digest, 32));
    shown[31] ^= 1;
    assert(!fastota_approve(shown));
    assert(fastota_approve(digest) && !fastota_approve(digest));
    check_status(FASTOTA_PREPARE, 0);
}
static void begin(unsigned size) {
    headers(size);
    approve();
    fastota_poll();
    check_status(FASTOTA_RECEIVE, 0);
}
static int packet(uint32_t offset, const uint8_t *bytes, unsigned n) {
    struct os_mbuf om = {.len = n + 4};
    assert(n <= sizeof om.data - 4);
    memcpy(om.data, &offset, 4);
    memcpy(om.data + 4, bytes, n);
    return access_chr(DATA, CONN, &om);
}
static void expect_failure(int error) {
    fastota_poll();
    check_status(FASTOTA_ERROR, error);
    assert(!mapped && !open_handle && boot == running && !restarts && begins == aborts + ends);
    fault = OK;
    disconnect();
    connect_peer(); /* immediately reuse the same numeric GAP handle */
    check_status(FASTOTA_IDLE, 0);
}
static void write_small(void) {
    begin(480);
    assert(!packet(0, image, 240));
    assert(!packet(240, image + 240, 240));
    assert(!check_status(FASTOTA_RECEIVE, 0)); /* no RAM credit */
    fastota_poll();
    assert(check_status(FASTOTA_RECEIVE, 0) == 480);
}

#include "guard_cases.h"

static void failures(void) {
    uint8_t b[20], shown[32];
    subscribe(false);
    assert(first_header(480));
    subscribe(true);
    assert(first_header(0));
    expect_failure(2);
    assert(first_header(SIZE + 1));
    expect_failure(2);
    assert(command(2));
    expect_failure(1);
    assert(command(5));
    expect_failure(1);
    assert(!first_header(480));
    assert(command(2)); /* truncated second header */
    expect_failure(2);
    assert(!first_header(480));
    clock_us += 15000000;
    expect_failure(3);
    headers(480);
    assert(!fastota_approve(digest)); /* GATT read did not authorize a snapshot */
    assert(packet(0, image, 120));
    expect_failure(1);
    headers(480);
    fastota_snapshot(b, shown);
    clock_us += 120000000;
    assert(!fastota_approve(shown));
    expect_failure(3);
    headers(480);
    fastota_snapshot(b, shown);
    disconnect();
    connect_peer();
    headers(480); /* same image and handle, different connection */
    assert(!fastota_approve(shown));
    assert(!command(4));
    expect_failure(3);
    headers(480);
    approve();
    fastota_cancel();
    expect_failure(3);
    assert(!begins && !writes);

    struct os_mbuf short_chain = {.len = 2, .declared = 20, .data = {1, 0}};
    assert(access_chr(CONTROL, CONN, &short_chain) == BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
    expect_failure(2);
    begin(480);
    assert(access_chr(DATA, CONN, &short_chain) == BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
    expect_failure(2);
    begin(480);
    short_chain.len = 10;
    short_chain.data[0] = 0;
    assert(access_chr(DATA, CONN, &short_chain) == BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
    expect_failure(2);

    headers(480);
    approve();
    fault = BAD_BEGIN;
    expect_failure(7);
    headers(480);
    approve();
    fault = DROP_BEGIN;
    expect_failure(3);
    begin(480);
    assert(packet(0, image, 0));
    expect_failure(2);
    begin(480);
    assert(packet(0, image, 241));
    expect_failure(2);
    begin(480);
    mtu(23);
    assert(packet(0, image, 17));
    expect_failure(2);
    begin(480);
    assert(!packet(0, image, 32) && packet(0, image, 32));
    expect_failure(2);
    begin(480);
    assert(packet(1, image, 1));
    expect_failure(2);
    begin(480);
    assert(packet(UINT32_MAX, image, 1));
    expect_failure(2);
    begin(320);
    assert(!packet(0, image, 240) && packet(240, image + 240, 81));
    expect_failure(2);
    begin(480);
    for (unsigned i = 0; i < 32; ++i)
        assert(!packet(i, image + i, 1));
    assert(packet(32, image + 32, 1));
    expect_failure(7);
    begin(480);
    assert(!packet(0, image, 240) && !packet(240, image + 240, 240));
    assert(command(3)); /* final packet accepted, no flash write yet */
    expect_failure(2);
    begin(480);
    subscribe(false);
    expect_failure(3);
    begin(480);
    clock_us += 30000000;
    expect_failure(3);
    begin(480);
    ble_hs_cfg.reset_cb(1);
    ble_hs_cfg.sync_cb();
    host_step(NULL);
    expect_failure(3);
    begin(480);
    assert(!packet(0, image, 240));
    assert(!command(4));
    expect_failure(3);
    assert(!writes);

    unsigned invalid[] = {0, 1, 3, 12, 13, 23, 32, 48, 80, 88};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t bad[120];
        memcpy(bad, image, sizeof bad);
        bad[invalid[i]] ^= 0x80;
        begin(480);
        assert(packet(0, bad, sizeof bad));
        expect_failure(6);
    }
    uint8_t bad[120];
    memcpy(bad, image, sizeof bad);
    memset(bad + 60, 'X', 20); /* no NUL in version field */
    begin(480);
    assert(packet(0, bad, sizeof bad));
    expect_failure(6);
    assert(!writes && !selections);

    begin(480);
    assert(!packet(0, image, 240));
    clock_us += 30000;
    fault = BAD_WRITE;
    expect_failure(4);
    begin(480);
    assert(!packet(0, image, 240));
    clock_us += 30000;
    fault = DROP_WRITE;
    expect_failure(3);
    begin(480);
    assert(!packet(0, image, 240));
    clock_us += 30000;
    fault = RECONNECT_WRITE;
    fastota_poll();
    fault = OK;
    assert(!open_handle && !check_status(FASTOTA_IDLE, 0));
    assert(packet(240, image + 240, 240));
    expect_failure(1);

    // No FINISH command. A bad first sector must stop an incomplete image.
    for (int fi = CORRUPT_WRITE; fi <= BAD_READ; ++fi) {
        if (fi == BAD_READ && !getenv("TEST_NO_MAP"))
            continue; // The mapped path has no flash read API call here.
        begin(8192);
        for (unsigned i = 0; i < 18; ++i)
            assert(!packet(i * 240, image + i * 240, 240));
        fault = fi;
        expect_failure(4);
        assert(!selections && used == 4096);
    }
    puts("PASS readback mismatch and read fault stopped at first sector before FINISH");
    write_small();
    flash[479] ^= 1; /* damaged flash must fail even if the sent stream was correct */
    assert(!command(3));
    expect_failure(5);
    write_small();
    flash[80] ^= 1;
    assert(!command(3));
    expect_failure(6);
    write_small();
    assert(!command(3));
    fastota_cancel();
    expect_failure(3);
    const int inject[] = {BAD_READ, DROP_READ, DROP_END, BAD_END, BAD_LENGTH, BAD_BOOT, BAD_READBACK};
    const int errors[] = {4, 3, 3, 6, 6, 8, 8};
    for (unsigned i = 0; i < sizeof inject / sizeof *inject; ++i) {
        write_small();
        assert(!command(3));
        fault = inject[i];
        expect_failure(errors[i]);
        if (i < 5)
            assert(!selections);
    }
    assert(selections == 2);
    puts("PASS protocol errors 1-8, physical approval, reconnects, timeouts, flash and boot failures");
}

static void transfer(unsigned total, unsigned payload) {
    unsigned sent = 0, written = 0, pending[32], head = 0, count = 0, packets = 0;
    unsigned w0 = writes, n0 = notifications;
    mtu(payload <= 16 ? 23 : 247);
    begin(total);
    host_step(NULL);
    assert(notice[1] == FASTOTA_RECEIVE && notice[16] == (payload <= 16 ? 16 : 240));
    assert(!notice[17] && u32(notice + 8) == total);
    for (unsigned tick = 0; written < total; ++tick) {
        assert(tick < total + 100); /* finite-window liveness */
        while (sent < total && count < 32) {
            unsigned n = total - sent < payload ? total - sent : payload;
            assert(!packet(sent, image + sent, n));
            sent += n;
            pending[(head + count++) % 32] = sent;
            ++packets;
        }
        clock_us += 5000;
        fastota_poll();
        if (!tick) {
            busy = true;
            host_step(NULL);
            busy = false;
            no_buffer = true;
            host_step(NULL);
            no_buffer = false;
            assert(notifications == n0 + 1);
        }
        host_step(NULL);
        written = check_status(FASTOTA_RECEIVE, 0);
        assert(written == used && written <= sent && u32(notice + 4) == written);
        while (count && pending[head] <= written) {
            head = (head + 1) % 32;
            --count;
        }
    }
    assert(!count && !memcmp(flash, image, total));
    assert(writes - w0 < packets && notifications - n0 < packets);
    if (payload == 240)
        assert(writes - w0 == (total + 4095) / 4096);
    assert(!command(3));
    check_status(FASTOTA_VERIFY, 0);
    fastota_poll();
    host_step(NULL);
    assert(check_status(FASTOTA_READY, 0) == total && notice[1] == FASTOTA_READY);
    assert(boot != running && !open_handle && ends + aborts == begins);
    assert(command(4));
    if (running == 0)
        assert(!command(5));
    clock_us += (running ? 8000000 : 150000) - 75001;
    host_step(NULL);
    assert(terminations == 0);
    ++clock_us;
    host_step(NULL);
    host_step(NULL);
    assert(terminations == 1);
    disconnect();
    clock_us += 74999;
    fastota_poll();
    assert(!restarts);
    ++clock_us;
    fastota_poll();
    assert(restarts == 1);
    printf("PASS slot %u->%u, %u bytes, payload %u, %u packets, %u writes, %u notifications, %s restart\n",
           running, boot, total, payload, packets, writes - w0, notifications - n0, running ? "auto" : "cmd5");
}

// Reach the second turn of the original ring before presenting a full
// flight. Stop the writer while the host task grants credits, then either
// cancel or complete under sustained backpressure.
static void raw_burst(unsigned fragment, bool cancel) {
    const unsigned bank = CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU >= 498 ? 32768 : 16384;
    unsigned total = bank * 6 + 117, sent = 0, ack = 0, seq = 0, ends[64], oldest = 0;
    uint8_t status[20], shown[32];
    struct os_mbuf first = {.len = 20, .data = {0x81}}, second = {.len = 18, .data = {2}};
    sha(image, total, digest);
    memcpy(first.data + 1, &total, 4);
    memcpy(first.data + 5, digest, 15);
    memcpy(second.data + 1, digest + 15, 17);
    mtu(CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU);
    assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
    fastota_snapshot(status, shown);
    assert(fastota_approve(shown));
    fastota_poll();
    bool ahead = false;
    for (unsigned step = 0; ack < total; ++step) {
        assert(step < 256);
        unsigned stop = sent < bank ? sent + 4096 : total;
        while (sent < stop && seq - oldest < 64) {
            unsigned n = stop - sent < fragment ? stop - sent : fragment;
            struct os_mbuf packet = {.len = n + 1};
            packet.data[0] = (uint8_t)seq;
            memcpy(packet.data + 1, image + sent, n);
            assert(!access_chr(DATA, CONN, &packet));
            sent += n;
            ends[seq++ % 64] = sent;
        }
        clock_us += 5000;
        fastota_poll();
        host_step(NULL);
        fastota_snapshot(status, shown);
        unsigned next = u32(status + 4);
        assert(status[1] == FASTOTA_RECEIVE && ack <= next && next <= sent);
        if (next > used && !getenv("TEST_SMALL_HEAP"))
            ahead = true;
        if (next == total)
            assert(used == total && !memcmp(image, flash, total));
        ack = next;
        while (oldest < seq && ends[oldest % 64] <= ack)
            ++oldest;
        if (cancel && sent > bank) {
            assert(ahead == !getenv("TEST_SMALL_HEAP"));
            fastota_cancel();
            expect_failure(3);
            return;
        }
    }
    assert(!cancel && ahead == !getenv("TEST_SMALL_HEAP"));
    assert(!command(3));
    fastota_poll();
    fastota_snapshot(status, shown);
    assert(status[1] == FASTOTA_READY && boot != running && !mapped && !open_handle);
    puts("PASS raw burst, second-turn growth, cancellation, monotonic credits and last-byte fence");
}

static void wide_progress(void) {
    uint32_t size = 98304;
    uLongf n = compressBound(size);
    uint8_t *wire = malloc(n + 4);
    assert(wire && compress2(wire + 4, &n, image, size, 0) == Z_OK);
    memcpy(wire, &size, 4);
    uint32_t total = n + 4;
    sha(image, size, digest);
    struct os_mbuf first = {.len = 20, .data = {0x86}}, second = {.len = 18, .data = {2}};
    memcpy(first.data + 1, &total, 4);
    memcpy(first.data + 5, digest, 15);
    memcpy(second.data + 1, digest + 15, 17);
    fast_vector = true;
    mtu(498);
    clock_us = 100000;
    assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
    approve();
    fastota_poll();
    host_step(NULL);
    unsigned before = notifications;
    for (unsigned i = 0; i < 32; ++i) {
        struct os_mbuf pkt = {.len = 495};
        pkt.data[0] = i;
        memcpy(pkt.data + 1, wire + i * 494, 494);
        clock_us += 5000;
        assert(!access_chr(DATA, CONN, &pkt));
        fastota_poll();
        host_step(NULL);
        if (i == 23)
            assert(notifications == before && check_status(FASTOTA_RECEIVE, 0) >= 8192);
    }
    assert(notifications == before + 1 && u32(notice + 4) >= 12288);
    clock_us += 23000;
    fastota_poll();
    host_step(NULL);
    assert(notifications == before + 1);
    clock_us += 1000;
    host_step(NULL);
    assert(notifications == before + 2 && u32(notice + 4) == 32 * 494);
    free(wire);
    fastota_cancel();
    expect_failure(3);
    puts("PASS FT01 MTU 498 cumulative credits and short-window idle flush");
}

static void batched_progress(void) {
    uint32_t size = 864;
    sha(image, size, digest);
    struct os_mbuf first = {.len = 20, .data = {0x81}}, second = {.len = 18, .data = {2}};
    memcpy(first.data + 1, &size, 4);
    memcpy(first.data + 5, digest, 15);
    memcpy(second.data + 1, digest + 15, 17);
    fast_vector = true;
    mtu(247);
    clock_us = 100000;
    assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
    approve();
    fastota_poll();
    host_step(NULL);
    unsigned before = notifications;
    assert(notice[1] == FASTOTA_RECEIVE && u32(notice + 4) == 0);
    for (int i=0;i<27;i++) {
        struct os_mbuf pkt = {.len = 33};
        pkt.data[0] = i;
        memcpy(pkt.data + 1, image + i*32, 32);
        assert(!access_chr(DATA, CONN, &pkt));
        if (i == 23) {
            clock_us += 5000;
            fastota_poll();
            host_step(NULL);
            assert(notifications == before && check_status(FASTOTA_RECEIVE, 0) == 768);
            clock_us += 7000;
            busy = true;
            host_step(NULL);
            busy = false;
            assert(notifications == before);
            host_step(NULL);
            assert(notifications == before+1 && u32(notice+4) == 768);
        }
    }
    fastota_poll();
    host_step(NULL);
    assert(notifications == before+2 && u32(notice+4) == size && !memcmp(image,flash,size));
    host_step(NULL);
    assert(notifications == before+2);
    fastota_cancel();
    expect_failure(3);
    puts("PASS FT01 progress batching: read, short flight, busy retry, final ACK, cancellation");
}

static void compact_transfer(unsigned size) {
    const unsigned fragment = CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU - 4;
    if (getenv("TEST_BURST")) {
        raw_burst(fragment, true);
        memset(flash, 0, sizeof flash);
        raw_burst(fragment, false);
        return;
    }
    struct os_mbuf info = {0};
    assert(!access_chr(5, CONN, &info) && info.len == 10 && !memcmp(info.data, "FT01", 4));
    sha(image, size, digest);
    for (unsigned trial = 0; trial < 3; ++trial) {
        mtu(CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU);
        struct os_mbuf first = {.len = 20, .data = {0x81}}, second = {.len = 18, .data = {2}};
        memcpy(first.data + 1, &size, 4);
        memcpy(first.data + 5, digest, 15);
        memcpy(second.data + 1, digest + 15, 17);
        assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
        uint8_t state[20], shown[32];
        fastota_snapshot(state, shown);
        assert(state[3] == 64 && (state[16] + 256u * state[17]) == fragment && fastota_approve(digest));
        fastota_poll();
        struct os_mbuf pkt = {0};
        unsigned sent = 0, seq = 0, ack = 0;
        while (sent < size) {
            unsigned n = size - sent > fragment ? fragment : size - sent;
            pkt.len = n + 1;
            pkt.data[0] = seq++;
            memcpy(pkt.data + 1, image + sent, n);
            if (trial == 0 && seq == 2) {
                pkt.data[0] = 0;
                assert(access_chr(DATA, CONN, &pkt));
                break;
            }
            if (trial == 1 && seq == 65) {
                assert(access_chr(DATA, CONN, &pkt));
                break;
            }
            assert(!access_chr(DATA, CONN, &pkt));
            sent += n;
            while (trial == 2 && ((sent + fragment - 1) / fragment - ack / fragment >= 64 || (sent == size && ack < size))) {
                clock_us += 5000;
                fastota_poll();
                fastota_snapshot(state, shown);
                assert(state[1] == FASTOTA_RECEIVE && u32(state + 4) > ack);
                ack = u32(state + 4);
            }
        }
        if (trial < 2) {
            expect_failure(trial ? 7 : 2);
            continue;
        }
        assert(!memcmp(flash, image, size) && !command(3));
        fastota_poll();
        fastota_snapshot(state, shown);
        assert(seq > 256 && state[1] == FASTOTA_READY && boot != running);
    }
    puts("PASS FT01 64 packets, wrap, duplicate, overflow and activation");
}

static void compressed_transfer(unsigned size, unsigned payload) {
    struct os_mbuf caps = {0};
    assert(!access_chr(3, CONN, &caps) && caps.len == 4 && !memcmp(caps.data, "ZL01", 4));
    mtu(payload <= 16 ? 23 : 247);
    bool delta = getenv("TEST_DP01") != NULL;
    uint8_t *input = image;
    unsigned bytes = size, prefix = delta ? 36 : 4;
    if (delta) {
        struct os_mbuf base_id = {0};
        assert(!access_chr(4, CONN, &base_id) && base_id.len == 36 && !memcmp(base_id.data, "DP01", 4));
        input = malloc(size + (size / 8191 + 1) * 6);
        assert(input);
        bytes = 0;
        for (unsigned off = 0; off < size;) {
            uint16_t n = size - off > 8191 ? 8191 : size - off;
            uint32_t src = (off / 8191) % 2 == 0 ? off : UINT32_MAX;
            memcpy(input + bytes, &src, 4);
            memcpy(input + bytes + 4, &n, 2);
            bytes += 6;
            for (unsigned j = 0; j < n; ++j)
                input[bytes++] = image[off + j] - (src == UINT32_MAX ? 0 : 0x5a);
            off += n;
        }
    }
    uLongf len = compressBound(bytes);
    uint8_t *wire = malloc(len + prefix + 1);
    assert(wire && compress2(wire + prefix, &len, input, bytes, 6) == Z_OK);
    if (delta) {
        memset(wire + 4, 0xab, 32);
        free(input);
    }
    unsigned total = (unsigned)len + prefix;
    memcpy(wire, &size, 4);
    sha(image, size, digest);
    for (int trial = 0; trial < 5; ++trial) {
        unsigned count = total + (trial == 1) - (trial == 2);
        wire[total] = 0x11;
        if (trial == 0) wire[total - 1] ^= 1;
        struct os_mbuf first = {.len = 20, .data = {delta ? 7 : 6}}, second = {.len = 18, .data = {2}};
        memcpy(first.data + 1, &count, 4);
        memcpy(first.data + 5, digest, 15);
        memcpy(second.data + 1, digest + 15, 17);
        assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
        approve();
        test_hash_bytes = 0;
        fastota_poll();
        unsigned sent = 0;
        while (sent < count) {
            unsigned n = count - sent < payload ? count - sent : payload;
            assert(!packet(sent, wire + sent, n));
            sent += n;
            if (trial == 3) {
                disconnect();
                break;
            }
            clock_us += 7000;
            fastota_poll();
            if (trial == 1 && sent == total) break; /* end arrived before declared tail */
        }
        if (trial == 0) wire[total - 1] ^= 1;
        if (trial < 4) {
            expect_failure(trial == 1 ? 2 : trial == 3 ? 3 : 6);
            continue;
        }
        assert(check_status(FASTOTA_RECEIVE, 0) == count);
        // Sparse mmap reads bypass esp_partition_read. The highest actual
        // write can stop at 4096 when previous failed attempts left matching
        // pages. Require every byte hashed, compared and independently reread.
        assert(test_hash_bytes == size && !memcmp(image, flash, size));
        assert(used == size || (mapped && used > 0 && used < size));
        assert(!command(3));
        fastota_poll();
        assert(check_status(FASTOTA_READY, 0) == count && boot != running);
        assert(used == size && test_hash_bytes == (size_t)size * 2);
    }
    free(wire);
    printf("PASS %s slot %u->%u, wire %u, image %u, payload %u, corrupt/tail/truncation/disconnect\n",
           delta ? "DP01" : "ZL01", running, boot, total, size, payload);
}


static void vector_transfer(unsigned total, unsigned payload, char **argv) {
    static uint8_t wire[SIZE];
    bool clear_tail = !strcmp(argv[8], "XZ blank suffix");
    bool busy_tail = !strcmp(argv[8], "XZ preserve suffix");
    bool sparse_edge = !strcmp(argv[8], "XZ sparse edge");
    unsigned end = (total + 4095) & ~4095u;
    if (clear_tail || busy_tail || sparse_edge) {
        assert(total > 98304 && end < 131072);
        memset(flash, sparse_edge ? 0xff : 0x31, 131072);
        memset(flash + end, 0xff, 131072 - end);
        if (busy_tail) flash[131071] = 0xa5;
        if (sparse_edge) flash[0] = flash[65536] = 0;
        grouped_edges = 0;
    }
    FILE *f = fopen(argv[4], "rb");
    assert(f);
    uint32_t len = (uint32_t)fread(wire, 1, sizeof wire, f);
    assert(len && fgetc(f) == EOF && !ferror(f));
    fclose(f);
    unsigned mode = (unsigned)atoi(argv[5]);
    bool fast = (mode & 0x80) != 0;
    fast_vector = fast;
    if (fast) {
        mtu(CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU);
        payload = CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU - 4;
    }
    int expected = atoi(argv[6]);
    unsigned failure = (unsigned)atoi(argv[7]);
    const int failures[] = {OK, BAD_MAP, BAD_RESUME, BAD_OFFSET, BAD_ERASE, DROP_ERASE, CORRUPT_OFFSET};
    assert(failure < sizeof failures / sizeof *failures);
    fault = failures[failure];
    struct os_mbuf first = {.len = 20}, second = {.len = 18, .data = {2}};
    sha(image, total, digest);
    first.data[0] = mode;
    memcpy(first.data + 1, &len, 4);
    memcpy(first.data + 5, digest, 15);
    memcpy(second.data + 1, digest + 15, 17);
    bool pe = !strncmp(argv[8], "PE01", 4);
    bulk_image = !strncmp(argv[8], "PE01 bulk ", 10);
    if (!strcmp(argv[8], "PE01 bulk bad write")) fault = BAD_WRITE;
    if (!strcmp(argv[8], "PE01 bulk drop write")) fault = DROP_WRITE;
    if (!strcmp(argv[8], "PE01 bulk corrupt write")) fault = CORRUPT_WRITE;
    if (!strcmp(argv[8], "PE01 bulk short")) fault = BAD_LENGTH;
    reject_at_select = !strcmp(argv[8], "PE01 bulk IDF reject");
    bool blank = !strcmp(argv[8], "PE01 blank");
    if (pe) {
        assert(end < SIZE);
        memset(flash, blank ? 0xff : 0x56, end);
        flash[end] = 0x56;
        erased = 0;
        second.len = 134;
        memcpy(second.data + 18, &total, 4);
        memcpy(second.data + 22, image, 112);
        if (!strcmp(argv[8], "PE01 mismatch")) second.data[22 + 48] ^= 1;
        if (!strcmp(argv[8], "PE01 oversize")) {
            memset(second.data + 18, 0xff, 4);
            assert(!access_chr(CONTROL, CONN, &first) && access_chr(CONTROL, CONN, &second));
            assert(!erased && !begins && !selections);
            puts("PASS PE01 oversize");
            return;
        }
    }
    bool paired = mode == 0x8b || mode == 0x8c;
    if (paired) {
        assert(bulk_image && first.len == 20 && second.len == 134);
        memcpy(first.data + first.len, second.data, second.len);
        first.len += second.len;
        if (!strcmp(argv[8], "PE01 bulk truncated")) --first.len;
        if (!strcmp(argv[8], "PE01 bulk wrong tail")) first.data[20] = 4;
        if (!strcmp(argv[8], "PE01 bulk wrong board")) first.data[42 + 80] ^= 1;
        if (!strcmp(argv[8], "PE01 bulk below threshold")) {
            uint32_t short_wire = 512 * 1024 - 1;
            memcpy(first.data + 1, &short_wire, 4);
        }
        if (access_chr(CONTROL, CONN, &first)) {
            assert(expected && !erased && !begins && !selections);
            uint8_t status[20], ignored[32];
            fastota_snapshot(status, ignored);
            assert(status[1] == FASTOTA_ERROR && status[2] == expected);
            printf("PASS BF01 %s rejected before confirmation\n", argv[8]);
            return;
        }
    } else {
        assert(!access_chr(CONTROL, CONN, &first) && !access_chr(CONTROL, CONN, &second));
    }
    if (pe) assert(!erased && !begins);
    bool cancel_early = !strcmp(argv[8], "PE01 cancel");
    bool block_erase = !strcmp(argv[8], "PE01 guard erase");
    bool block_receive = !strcmp(argv[8], "PE01 guard receive");
    bool revoke_early = !strcmp(argv[8], "PE01 guard revoke");
    bool early = !strcmp(argv[8], "PE01 handshake") || !strcmp(argv[8], "PE01 partial") ||
                 cancel_early || block_erase || block_receive || revoke_early;
    unsigned rounds = !strcmp(argv[8], "PE01 handshake") ? 33 : 1;
    if (early) {
        uint8_t status[20], shown[32];
        fastota_snapshot(status, shown);
        app_state = ESP_OTA_IMG_PENDING_VERIFY;
        assert(!fastota_preerase(shown));
        app_state = ESP_OTA_IMG_VALID;
        shown[0] ^= 1;
        assert(!fastota_preerase(shown));
        assert(fastota_preerase(digest) && !fastota_preerase(digest));
        if (block_erase) {
            decision[FASTOTA_INSTALL] = FASTOTA_DENY_BUSY;
            expect_failure(FASTOTA_DENY_BUSY);
            assert(!erased && !begins && !selections && checks[FASTOTA_INSTALL] == 1);
            puts("PASS PE01 guard before first erase");
            return;
        }
        for (unsigned i = 0; i < rounds; ++i) fastota_poll();
        fastota_snapshot(status, shown);
        assert(status[1] == FASTOTA_CONFIRM && !used && !selections);
        assert(erased && erased <= end && (rounds == 1 || erased == end));
        if (cancel_early || revoke_early) {
            if (revoke_early)
                assert(fastota_revoke(fastota_guard_token(), FASTOTA_DENY_POWER_MODE));
            else
                fastota_cancel();
            fastota_poll();
            fastota_snapshot(status, shown);
            assert(status[1] == FASTOTA_ERROR && !used && !selections && boot == running);
            assert(status[2] == (revoke_early ? FASTOTA_DENY_POWER_MODE : 3));
            assert(!mapped && !open_handle && begins == aborts && !fastota_approve(digest));
            puts(revoke_early ? "PASS PE01 revoke before approval" : "PASS PE01 cancel before approval");
            return;
        }
    }
    approve();
    if (block_receive) {
        decision[FASTOTA_INSTALL] = FASTOTA_DENY_FAULT;
        expect_failure(FASTOTA_DENY_FAULT);
        assert(!writes && !selections && checks[FASTOTA_INSTALL] == 2);
        puts("PASS PE01 guard after local pre-erase");
        return;
    }
    if (!strcmp(argv[8], "PE01 bulk guard activate"))
        decision[FASTOTA_ACTIVATE] = FASTOTA_DENY_MOTION;
    bool wait_data = strstr(argv[8], "bulk wait for DATA") != NULL;
    if (pe && (!expected || wait_data)) {
        fastota_poll();
        assert(!used && (direct_expected() ? !prepared && !open_handle : prepared));
#ifdef CONFIG_FASTOTA_PREERASE_ALL
        assert(erased == (blank ? 0 : end));
#else
        assert(erased == (blank || bulk_image ? 0 : early && rounds > 1 ? end : 65536));
#endif
    }
    uint8_t state[20], ignored[32];
    unsigned sent = 0, ack = 0, seq = 0;
    if (wait_data) {
        assert(paired && !used && !erased && !selections);
        clock_us += 8000;
        busy = true;
        host_step(NULL);
        fastota_poll();
        assert(!erased && !used && !selections);
        busy = false;
        host_step(NULL);
        assert(notice[1] == FASTOTA_RECEIVE && !u32(notice + 4));
        if (strstr(argv[8], "revoke"))
            assert(fastota_revoke(fastota_guard_token(), FASTOTA_DENY_POWER_MODE));
        for (unsigned i = 0; i < 3; ++i)
            fastota_poll();
        assert(!used && !selections && running == boot);
        if (expected) {
            assert(erased == (expected == 3 ? 65536u : 0u));
            expect_failure(expected);
            printf("PASS %s error %d\n", argv[8], expected);
            return;
        }
        assert(erased == 65536 && !check_status(FASTOTA_RECEIVE, 0));
    }
    if (!strcmp(argv[8], "XZ host credits")) {
        // Hold the writer idle while a complete legacy flight arrives.
        // No credits below the threshold or with only the base ring.
        fastota_poll();
        assert(len > 32 * payload && payload == 229);
        for (unsigned i = 0; i < 32; ++i) {
            assert(!packet(sent, wire + sent, payload));
            sent += payload;
            host_step(NULL);
            fastota_snapshot(state, ignored);
            unsigned credit = u32(state + 4);
            assert(credit == ((i == 31 && !getenv("TEST_SMALL_HEAP")) ? sent : 0));
            assert(!used && credit < len);
        }
    }
    for (unsigned tick = 0;; ++tick) {
        assert(tick <= len + 5000);
        clock_us += 8000;
        fastota_poll();
        fastota_snapshot(state, ignored);
        if (state[1] == FASTOTA_ERROR || state[1] == FASTOTA_READY)
            break;
        if (paired && state[1] == FASTOTA_VERIFY) {
            assert(u32(state + 4) == len && sent == len && !selections);
            continue;
        }
        assert(state[1] == FASTOTA_RECEIVE && u32(state + 4) <= sent && u32(state + 4) >= ack);
        ack = u32(state + 4);
        if (ack == len) {
            assert(!paired || !strcmp(argv[8], "PE01 bulk late finish"));
            if (bulk_image) {
                assert(bulk_reads >= total - 8192 && bulk_reads < total);
                if (!strcmp(argv[8], "PE01 bulk damaged")) flash[640] ^= 1;
                if (!strcmp(argv[8], "PE01 bulk swapped")) {
                    flash[640] ^= 1;
                    sha(flash, total - 32, flash + total - 32);
                }
                if (!strcmp(argv[8], "PE01 bulk read fault")) fault = BAD_READ;
                if (!strcmp(argv[8], "PE01 bulk canceled")) fault = DROP_READ;
                if (!strcmp(argv[8], "PE01 bulk header")) flash[23] = 0;
            }
            assert(!command(3));
        } else if (sent < len && sent - ack < 16 * payload) {
            unsigned n = len - sent < payload ? len - sent : payload;
            if (fast) {
                struct os_mbuf pkt = {.len = n + 1};
                pkt.data[0] = (uint8_t)seq++;
                memcpy(pkt.data + 1, wire + sent, n);
                assert(!access_chr(DATA, CONN, &pkt));
            } else {
                assert(!packet(sent, wire + sent, n));
            }
            sent += n;
            if (paired && !strcmp(argv[8], "PE01 bulk early finish")) {
                assert(sent < len && command(3));
            } else if (sent == len && !strcmp(argv[8], "PE01 bulk legacy finish")) {
                assert(!paired && command(3));
            } else if (paired && sent == len && strcmp(argv[8], "PE01 bulk late finish")) {
                assert(!command(3));
                assert(check_status(FASTOTA_RECEIVE, 0) < len && !selections);
                if (!strcmp(argv[8], "PE01 bulk duplicate finish")) assert(command(3));
                if (!strcmp(argv[8], "PE01 bulk cancel finish")) assert(!command(4));
                if (!strcmp(argv[8], "PE01 bulk disconnect finish")) disconnect();
            }
        }
    }
    if (expected) {
        if (state[1] != FASTOTA_ERROR || (expected > 0 && state[2] != expected))
            fprintf(stderr, "%s expected %d got %u/%u\n", argv[8], expected, state[1], state[2]);
        assert(state[1] == FASTOTA_ERROR && (expected < 0 || state[2] == expected));
        assert(boot == running && !selections);
    } else {
        assert(state[1] == FASTOTA_READY && boot != running && selections == 1);
        assert(!memcmp(flash, image, total));
        if (bulk_image) {
            assert(ends == (direct_expected() ? 0u : 1u));
            assert((direct_writes != 0) == direct_expected());
            assert(getenv("TEST_DEBUGGER") ? bulk_reads > total : bulk_reads == total);
        }
        if (pe) assert(erased == (blank ? 0 : end) && flash[end] == 0x56);
        if (clear_tail) assert(grouped_edges == 2);
        if (busy_tail) assert(!grouped_edges && flash[131071] == 0xa5);
        if (sparse_edge) assert(!grouped_edges);
    }
    if (strstr(argv[8], "bulk guard")) {
        assert(checks[FASTOTA_INSTALL] == 1 && checks[FASTOTA_ACTIVATE] == 1);
        assert(direct_writes && !memcmp(flash, image, total));
    }
    assert(!mapped && !open_handle && begins == ends + aborts);
    printf("PASS %s mode %u payload %u error %u\n", argv[8], mode, payload, state[2]);
}

#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
#include "signed_cases.h"
#endif
int main(int argc, char **argv) {
    assert(argc >= 3);
    running = boot = (unsigned)atoi(argv[1]);
    bool missing = getenv("TEST_MISSING_GUARD") != NULL;
    if (missing) {
        entry_test = true;
        reset_reason = ESP_RST_SW;
        assert(!fastota_enter_fbl() && !restarts && !fastota_take_request());
        entry_test = false;
    } else if (!getenv("SG_CASE")) test_entry();
    if (getenv("TEST_GUARD") || (argc == 9 && strstr(argv[8], "guard")) || getenv("SG_CASE"))
        register_guard();
    if (getenv("TEST_GUARD"))
        guard_entry();
    unsigned payload = (unsigned)atoi(argv[2]);
    unsigned total = payload == 113 ? SIZE : 32784;
    for (unsigned i = 288; i < total; ++i)
        image[i] = (uint8_t)(i * 13 + i / 239);
    image[0] = 0xe9;
    image[1] = 1;
    image[3] = 0x2f;
    image[12] = 5;
    image[29] = 1;
    memcpy(image + 32, "\x32\x54\xcd\xab", 4);
    memcpy(image + 48, TEST_VERSION, sizeof TEST_VERSION);
    memcpy(image + 80, EXPECT_PRODUCT, sizeof EXPECT_PRODUCT);
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
    if (getenv("SG_CASE")) {
        signed_case(getenv("SG_CASE"));
        printf("PASS SG01 %s\n", getenv("SG_CASE"));
        return 0;
    }
#endif
#ifdef CONFIG_FASTOTA_RV_BULK
    test_flash_id = 0;
    assert(!fastota_start());
    test_flash_id = 0x204016;
    assert(!fastota_start());
    test_flash_id = 0x464016;
#endif
    ++otadata.size;
    assert(!fastota_start());
    --otadata.size;
    slots[1 - running].address = slots[running].address;
    assert(!fastota_start());
    slots[1 - running].address = running ? 0x10000 : 0x200000;
    assert(fastota_start() && !fastota_start());
    assert(!fastota_enter_fbl() && !restarts && !fastota_take_request());
    ble_hs_cfg.sync_cb();
    host_step(NULL);
    connect_peer();
    check_status(FASTOTA_IDLE, 0);
    if (missing) {
        headers(480);
        approve();
        expect_failure(FASTOTA_DENY_UNKNOWN);
        assert(!begins && !erased && !selections);
        puts("PASS missing required guard denies entry and installation");
        return 0;
    }
    if (getenv("TEST_GUARD")) {
        if (getenv("TEST_REVOKE"))
            guard_revoke();
        else
            guard_transfer();
        return 0;
    }
#ifdef CONFIG_FASTOTA_RV_BULK
    struct os_mbuf rb = {0};
    assert(!access_chr(10, CONN, &rb) && rb.len == 99);
    assert(!memcmp(rb.data, "RB01", 4) && rb.data[4] == 1 && rb.data[23] == EXPECT_BOARD);
    assert(!memcmp(rb.data + 24, "FT01", 4) && !memcmp(rb.data + 34, EXPECT_PRODUCT, sizeof EXPECT_PRODUCT));
    for (unsigned i = 34 + sizeof EXPECT_PRODUCT; i < 66; i++) assert(!rb.data[i]);
    assert(rb.data[66] == 1);
    for (unsigned i = 67; i < rb.len; i++) assert(rb.data[i] == 0xab);
#endif
    if (payload == 240) {
        failures();
        uint8_t wrong[120];
        memcpy(wrong, image, sizeof wrong);
        memcpy(wrong + 80, WRONG_PRODUCT, sizeof WRONG_PRODUCT);
        if (argc >= 5 && *argv[4]) {
            FILE *other = fopen(argv[4], "rb");
            assert(other && fread(wrong, 1, sizeof wrong, other) == sizeof wrong);
            fclose(other);
        }
        unsigned before = writes, previous_selections = selections;
        begin(480);
        assert(!packet(0, wrong, 111));
        assert(packet(111, wrong + 111, 9)); /* first complete descriptor */
        expect_failure(6);
        assert(writes == before && selections == previous_selections);
        printf("PASS %s rejected %.31s before image write and slot selection\n", EXPECT_NAME, wrong + 80);
    }
    if (argc >= 4 && *argv[3]) {
        FILE *f = fopen(argv[3], "rb");
        assert(f);
        total = (unsigned)fread(image, 1, sizeof image, f);
        assert(total >= 4096 && fgetc(f) == EOF && !ferror(f));
        fclose(f);
    }
    if (argc == 9)
        vector_transfer(total, payload, argv);
    else if (getenv("TEST_WIDE_ACK"))
        wide_progress();
    else if (getenv("TEST_ACK_BATCH"))
        batched_progress();
    else if (getenv("TEST_FT01"))
        compact_transfer(total);
    else if (getenv("TEST_ZL01") || getenv("TEST_DP01"))
        compressed_transfer(total, payload);
    else
        transfer(total, payload);
    return 0;
}
