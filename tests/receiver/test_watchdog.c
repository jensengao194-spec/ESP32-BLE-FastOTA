// Reset volatile process state between boots while preserving the simulated
// RTC retention words. Exercise the same policy that runs in the C3 app.
#include "../../firmware/components/fastota/fastota_watchdog.c"
#include <stdio.h>

static esp_partition_t slots[] = {
    {.type = ESP_PARTITION_TYPE_APP, .subtype = ESP_PARTITION_SUBTYPE_APP_OTA_0, .address = 0x10000, .size = 0x1f0000},
    {.type = ESP_PARTITION_TYPE_APP, .subtype = ESP_PARTITION_SUBTYPE_APP_OTA_1, .address = 0x200000, .size = 0x1f0000}
};
static unsigned running, selected, rollbacks;
static int reason;
static esp_ota_img_states_t state;
static bool bad_version, absent, wrong_product, damaged;
static uint8_t partition_count = 2;

int esp_reset_reason(void) { return reason; }
uint8_t esp_ota_get_app_partition_count(void) { return partition_count; }
const esp_partition_t *esp_ota_get_running_partition(void) { return slots + running; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return slots + selected; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *part) {
    assert(part == slots + running);
    return absent ? NULL : slots + (1 - running);
}
int esp_ota_get_state_partition(const esp_partition_t *part, esp_ota_img_states_t *out) {
    assert(part == slots + (1 - running));
    *out = state;
    return ESP_OK;
}
int esp_ota_get_partition_description(const esp_partition_t *part, esp_app_desc_t *desc) {
    assert(part == slots + (1 - running));
    *desc = *esp_app_get_description();
    if (bad_version) desc->version[0] = 1;
    if (wrong_product)
        desc->project_name[0] ^= 1;
    return ESP_OK;
}
int esp_ota_mark_app_invalid_rollback_and_reboot(void) {
    assert(!absent && !wrong_product && selected == running && state == ESP_OTA_IMG_VALID);
    if (damaged)
        return ESP_FAIL;
    ++rollbacks;
    selected ^= 1;
    return ESP_OK;
}
static void boot(int cause, unsigned expected) {
    reason = cause;
    inspected = false;
    streak = 0;
    assert(fastota_watchdog_boot() == expected);
    assert(fastota_watchdog_boot() == expected);
}
static void four(void) {
    boot(ESP_RST_POWERON, 0);
    boot(ESP_RST_INT_WDT, 1);
    boot(ESP_RST_TASK_WDT, 2);
    boot(ESP_RST_WDT, 3);
    boot(ESP_RST_TASK_WDT, 4);
}

int main(void) {
    state = ESP_OTA_IMG_VALID;
    const int clear[] = {ESP_RST_SW, ESP_RST_EXT, ESP_RST_PANIC, ESP_RST_BROWNOUT,
                         ESP_RST_POWERON, ESP_RST_DEEPSLEEP};
    for (unsigned i = 0; i < sizeof clear / sizeof *clear; ++i) {
        four();
        boot(clear[i], 0);
        boot(ESP_RST_WDT, 1);
    }
    four();
    retained.check ^= 1;
    boot(ESP_RST_WDT, 0);
    four();
    retained.build ^= 1;
    retained.check ^= 1;
    boot(ESP_RST_WDT, 0);
    four();
    running = selected = 1;
    boot(ESP_RST_WDT, 0);
    for (int i = 0; i < 6; ++i) {
        state = i;
        if (state == ESP_OTA_IMG_VALID)
            continue;
        four();
        boot(ESP_RST_WDT, 5);
        boot(ESP_RST_SW, 5);
    }
    state = ESP_OTA_IMG_VALID;
    absent = true;
    four();
    boot(ESP_RST_WDT, 5);
    absent = false;
    partition_count = 3;
    four();
    boot(ESP_RST_TASK_WDT, 5);
    partition_count = 2;
    wrong_product = true;
    four();
    boot(ESP_RST_WDT, 5);
    wrong_product = false;
    bad_version = true;
    four();
    boot(ESP_RST_WDT, 5);
    bad_version = false;
    slots[0].size -= 4096;
    four();
    boot(ESP_RST_WDT, 5);
    slots[0].size += 4096;
    slots[0].address += 65536;
    four();
    boot(ESP_RST_WDT, 5);
    slots[0].address -= 65536;
    damaged = true;
    four();
    boot(ESP_RST_WDT, 5);
    boot(ESP_RST_TASK_WDT, 5);
    damaged = false;
    four();
    selected ^= 1;
    boot(ESP_RST_WDT, 5);
    assert(!rollbacks);
    selected = running;
    for (unsigned i = 1; i <= 2; ++i) {
        four();
        assert(rollbacks == i - 1);
        boot(ESP_RST_INT_WDT, 5);
        assert(rollbacks == i && selected != running);
        running = selected;
        boot(ESP_RST_SW, 0);
    }
    puts("PASS watchdog: reset classification, retention, damaged peer, recovery and fifth-reset rollback");
}
