/* Only the external IDF, radio and clock interfaces are substituted. */
#pragma once
#include "sdkconfig.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void esp_fill_random(void *p, size_t n);
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(lock) do { assert(!*(lock)); ++*(lock); } while (0)
#define portEXIT_CRITICAL(lock) do { assert(*(lock) == 1); --*(lock); } while (0)

typedef int esp_err_t;
typedef uint32_t esp_ota_handle_t;
#define RTC_NOINIT_ATTR
typedef enum {
    ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID,
    ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED
} esp_ota_img_states_t;
typedef int esp_reset_reason_t;
enum { ESP_RST_POWERON, ESP_RST_SW, ESP_RST_WDT, ESP_RST_PANIC, ESP_RST_BROWNOUT, ESP_RST_EXT,
       ESP_RST_TASK_WDT, ESP_RST_INT_WDT, ESP_RST_DEEPSLEEP };
enum {
    ESP_OK, ESP_ERR_NO_MEM, ESP_ERR_OTA_VALIDATE_FAILED, ESP_FAIL, ESP_ERR_NOT_FOUND,
    ESP_PARTITION_TYPE_APP, ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA,
    ESP_PARTITION_SUBTYPE_APP_OTA_0 = 16, ESP_PARTITION_SUBTYPE_APP_OTA_1
};
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffeU
typedef struct { unsigned type, subtype, address, size, erase_size; bool encrypted; } esp_partition_t;
typedef struct { uint32_t offset, size; } esp_partition_pos_t;
typedef struct {
    uint32_t image_len;
    struct { uint8_t hash_appended; } image;
    uint8_t image_digest[32];
} esp_image_metadata_t;
#ifdef CONFIG_FASTOTA_RV_BULK
extern uint32_t test_flash_id;
static inline esp_err_t esp_flash_read_id(void *chip, uint32_t *value) {
    assert(!chip);
    *value = test_flash_id;
    return test_flash_id ? ESP_OK : ESP_FAIL;
}
#endif
static inline bool esp_cpu_dbgr_is_attached(void) { return getenv("TEST_DEBUGGER") != NULL; }
int64_t esp_timer_get_time(void);
static inline uint32_t esp_get_free_heap_size(void) {
    return getenv("TEST_SMALL_HEAP") ? 4096 : 180000;
}
void esp_restart(void);
int esp_reset_reason(void);
int xPortInIsrContext(void);
int esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
uint8_t esp_ota_get_app_partition_count(void);
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_boot_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
const esp_partition_t *esp_partition_find_first(int, int, const char *);
int esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
int esp_ota_write(esp_ota_handle_t, const void *, size_t);
int esp_ota_resume(const esp_partition_t *, size_t, size_t, esp_ota_handle_t *);
int esp_ota_write_with_offset(esp_ota_handle_t, const void *, size_t, uint32_t);
int esp_partition_erase_range(const esp_partition_t *, size_t, size_t);
int esp_ota_end(esp_ota_handle_t);
int esp_ota_abort(esp_ota_handle_t);
int esp_ota_set_boot_partition(const esp_partition_t *);
int esp_partition_get_sha256(const esp_partition_t *, uint8_t *);
int esp_partition_read(const esp_partition_t *, size_t, void *, size_t);
int esp_partition_write(const esp_partition_t *, size_t, const void *, size_t);
int esp_image_get_metadata(const esp_partition_pos_t *, esp_image_metadata_t *);

#define PSA_HASH_OPERATION_INIT {0}
enum { PSA_SUCCESS, PSA_ALG_SHA_256 };
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
typedef CC_SHA256_CTX psa_hash_operation_t;
#else
#include <openssl/evp.h>
typedef struct { EVP_MD_CTX *ctx; } psa_hash_operation_t;
#endif
static inline int psa_crypto_init(void) { return 0; }
static inline int psa_hash_setup(psa_hash_operation_t *h, int alg) {
    assert(alg == PSA_ALG_SHA_256);
#ifdef __APPLE__
    return !CC_SHA256_Init(h);
#else
    h->ctx = EVP_MD_CTX_new();
    return !h->ctx || !EVP_DigestInit_ex(h->ctx, EVP_sha256(), NULL);
#endif
}
extern size_t test_hash_bytes;
static inline int psa_hash_update(psa_hash_operation_t *h, const uint8_t *p, size_t n) {
    test_hash_bytes += n;
#ifdef __APPLE__
    return !CC_SHA256_Update(h, p, (CC_LONG)n);
#else
    return !EVP_DigestUpdate(h->ctx, p, n);
#endif
}
static inline int psa_hash_finish(psa_hash_operation_t *h, uint8_t *out, size_t cap, size_t *len) {
    assert(cap == 32);
    *len = 32;
#ifdef __APPLE__
    return !CC_SHA256_Final(out, h);
#else
    return !EVP_DigestFinal_ex(h->ctx, out, NULL);
#endif
}
static inline void psa_hash_abort(psa_hash_operation_t *h) {
#ifndef __APPLE__
    EVP_MD_CTX_free(h->ctx);
#endif
    memset(h, 0, sizeof *h);
}

#define BLE_HS_CONN_HANDLE_NONE UINT16_MAX
#define BLE_HS_FOREVER (-1)
enum {
    BLE_GATT_ACCESS_OP_READ_CHR, BLE_GATT_ACCESS_OP_WRITE_CHR, BLE_GATT_SVC_TYPE_PRIMARY,
    BLE_ATT_ERR_READ_NOT_PERMITTED, BLE_ATT_ERR_WRITE_NOT_PERMITTED, BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN,
    BLE_ATT_ERR_INSUFFICIENT_RES, BLE_GAP_EVENT_CONNECT, BLE_GAP_EVENT_DISCONNECT, BLE_GAP_EVENT_SUBSCRIBE,
    BLE_GAP_EVENT_MTU, BLE_GAP_CONN_MODE_UND, BLE_GAP_DISC_MODE_GEN, BLE_L2CAP_CID_ATT,
    BLE_GATT_CHR_F_READ = 1, BLE_GATT_CHR_F_WRITE = 2, BLE_GATT_CHR_F_WRITE_NO_RSP = 4,
    BLE_GATT_CHR_F_NOTIFY = 8, BLE_HS_ADV_F_DISC_GEN = 2, BLE_HS_ADV_F_BREDR_UNSUP = 4,
    BLE_HCI_LE_PHY_2M_PREF_MASK = 2,
};
typedef struct { unsigned bits; } ble_uuid_t;
typedef struct { ble_uuid_t u; uint8_t value[16]; } ble_uuid128_t;
#define BLE_UUID128_INIT(...) {{128}, {__VA_ARGS__}}
struct os_mbuf {
    uint16_t len;
    uint8_t data[512];
    const struct os_mbuf *next;
    uint16_t declared;
};
#define om_data data
#define om_len len
#define OS_MBUF_PKTLEN(m) ((m)->declared ? (m)->declared : (m)->len)
struct ble_gatt_access_ctxt { int op; struct os_mbuf *om; };
struct ble_gatt_chr_def {
    const ble_uuid_t *uuid;
    int flags;
    int (*access_cb)(uint16_t, uint16_t, struct ble_gatt_access_ctxt *, void *);
    void *arg;
    uint16_t *val_handle;
};
struct ble_gatt_svc_def {
    int type;
    const ble_uuid_t *uuid;
    const struct ble_gatt_chr_def *characteristics;
};
struct ble_hs_adv_fields {
    int flags, num_uuids128, uuids128_is_complete, name_len, name_is_complete;
    const ble_uuid128_t *uuids128;
    const uint8_t *name;
};
struct ble_gap_adv_params { int conn_mode, disc_mode, itvl_min, itvl_max; };
#define BLE_ERR_REM_USER_CONN_TERM 0x13
int ble_gap_terminate(uint16_t, uint8_t);
struct ble_gap_upd_params { int itvl_min, itvl_max, supervision_timeout; };
struct ble_gap_event {
    int type;
    struct { uint16_t conn_handle; int status; } connect;
    struct { struct { uint16_t conn_handle; } conn; } disconnect;
    struct { uint16_t conn_handle, attr_handle; bool cur_notify; } subscribe;
    struct { uint16_t conn_handle, channel_id, value; } mtu;
};
typedef int (*GapCallback)(struct ble_gap_event *, void *);
struct ble_npl_event { int unused; };
struct ble_npl_callout { void (*run)(struct ble_npl_event *); };
extern struct HostConfig { void (*reset_cb)(int); void (*sync_cb)(void); } ble_hs_cfg;
int ble_gatts_add_svcs(const struct ble_gatt_svc_def *);
struct os_mbuf *ble_hs_mbuf_from_flat(const void *, size_t);
int ble_gatts_notify_custom(uint16_t, uint16_t, struct os_mbuf *);
int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *);
int ble_gap_adv_rsp_set_fields(const struct ble_hs_adv_fields *);
int ble_gap_adv_start(uint8_t, void *, int, const struct ble_gap_adv_params *, GapCallback, void *);
int ble_npl_callout_init(struct ble_npl_callout *, void *, void (*)(struct ble_npl_event *), void *);
int ble_gap_set_data_len(uint16_t, uint16_t, uint16_t);
int ble_gap_set_prefered_le_phy(uint16_t, uint8_t, uint8_t, uint16_t);
int ble_gap_update_params(uint16_t, const struct ble_gap_upd_params *);
static inline int os_mbuf_copydata(const struct os_mbuf *om, unsigned off, unsigned n, void *dst) {
    uint8_t *to = dst;
    for (; om && n; om = om->next) {
        if (off >= om->len) {
            off -= om->len;
            continue;
        }
        unsigned count = om->len - off;
        if (count > n)
            count = n;
        memcpy(to, om->data + off, count);
        to += count;
        n -= count;
        off = 0;
    }
    return n ? -1 : 0;
}
static inline int os_mbuf_append(struct os_mbuf *om, const void *src, size_t n) {
    assert(om->len + n <= sizeof om->data);
    memcpy(om->data + om->len, src, n);
    om->len += n;
    return 0;
}
#ifdef CONFIG_FASTOTA_RV_BULK
#define EXPECT_PRODUCT "fastota_xmcd"
#else
#define EXPECT_PRODUCT "fastota_demo"
#endif
#define EXPECT_NAME "FastOTA-C3"
#define EXPECT_BOARD 0xc3
#define TEST_VERSION "test-version"
#define WRONG_PRODUCT "other_target"
typedef struct { char project_name[32], version[32]; uint8_t app_elf_sha256[32]; } esp_app_desc_t;
static inline const esp_app_desc_t *esp_app_get_description(void) {
    static const esp_app_desc_t demo = {.project_name = EXPECT_PRODUCT, .version = "1.2.0"};
    return &demo;
}
int esp_ota_get_partition_description(const esp_partition_t *, esp_app_desc_t *);
int esp_ota_mark_app_invalid_rollback_and_reboot(void);
typedef uint32_t esp_partition_mmap_handle_t;
#define ESP_PARTITION_MMAP_DATA 0
int esp_partition_mmap(const esp_partition_t *, size_t, size_t, int, const void **, esp_partition_mmap_handle_t *);
void esp_partition_munmap(esp_partition_mmap_handle_t);
static inline int ble_svc_gap_device_name_set(const char *s) { return strcmp(s, EXPECT_NAME); }
static inline bool ble_gap_adv_active(void) { return false; }
static inline int ble_att_set_preferred_mtu(unsigned n) { assert(n == CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU); return 0; }
static inline int ble_npl_callout_reset(struct ble_npl_callout *t, unsigned ms) {
    assert(t->run && ms);
    return 0;
}
static inline unsigned ble_npl_time_ms_to_ticks32(unsigned ms) { return ms; }
static inline int nimble_port_init(void) { return 0; }
static inline void ble_svc_gap_init(void) {}
static inline void ble_svc_gatt_init(void) {}
static inline int ble_gatts_count_cfg(const struct ble_gatt_svc_def *svc) { return !svc; }
static inline int ble_hs_util_ensure_addr(int privacy) { return privacy; }
static inline int ble_hs_id_infer_auto(int privacy, uint8_t *type) { *type = 0; return privacy; }
static inline void *nimble_port_get_dflt_eventq(void) { return NULL; }
static inline void nimble_port_run(void) {}
static inline void nimble_port_freertos_deinit(void) {}
static inline void nimble_port_freertos_init(void (*task)(void *)) { (void)task; }
