#include "fastota_watchdog.h"
#include "app_checks.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef FASTOTA_HOST_TEST
#include "ota_fixture.h"
#else
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#endif

// The first four resets never write flash. Associate the streak with both
// the slot and the build so a trial rollback cannot charge the healthy app.
typedef struct {
    uint32_t address, build, count, check;
} WatchdogRecord;
static RTC_NOINIT_ATTR volatile WatchdogRecord retained;
static bool inspected;
static unsigned streak;

static bool watchdog_reset(esp_reset_reason_t reason) {
    return reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT;
}

static bool can_fall_back(const esp_partition_t *app) {
    if (esp_ota_get_app_partition_count() != 2)
        return false;
    const esp_partition_t *peer = esp_ota_get_next_update_partition(app);
    esp_ota_img_states_t state;
    esp_app_desc_t desc;
    if (!peer || !app->size || peer->size != app->size ||
        (app->address | peer->address) % 65536 || app->size % 4096 ||
        (app->address < peer->address ? peer->address - app->address :
                                        app->address - peer->address) < app->size)
        return false;
    // IDF's invalidation API acts on the selected OTA record. Never mark
    // another slot invalid when the running and selected partitions differ.
    return app == esp_ota_get_boot_partition() && peer->type == ESP_PARTITION_TYPE_APP &&
           peer->subtype == (app->subtype ^ 1) && peer->address != app->address &&
           esp_ota_get_state_partition(peer, &state) == ESP_OK && state == ESP_OTA_IMG_VALID &&
           esp_ota_get_partition_description(peer, &desc) == ESP_OK &&
           fastota_version_valid(desc.version) &&
           !strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof desc.project_name);
}

unsigned fastota_watchdog_boot(void) {
    if (inspected)
        return streak;
    inspected = true;
    const esp_partition_t *app = esp_ota_get_running_partition();
    if (!app || app->type != ESP_PARTITION_TYPE_APP ||
        (app->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 && app->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1))
        return 0;

    uint32_t build;
    memcpy(&build, esp_app_get_description()->app_elf_sha256, sizeof build);
    const uint32_t seal = 0x57445435u ^ app->address ^ build;
    const uint32_t old = retained.count;
    const esp_reset_reason_t reason = esp_reset_reason();
    if (retained.address == app->address && retained.build == build &&
        old <= FASTOTA_WATCHDOG_LIMIT && retained.check == (seal ^ old)) {
        if (old == FASTOTA_WATCHDOG_LIMIT && reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT)
            streak = old; // No safe peer. Stay in recovery across warm resets.
        else if (watchdog_reset(reason))
            streak = old + 1;
    }
    retained.address = app->address;
    retained.build = build;
    retained.count = streak;
    retained.check = seal ^ streak;
    if (streak == FASTOTA_WATCHDOG_LIMIT && can_fall_back(app)) {
        // The SDK validates the complete peer image before marking this
        // slot INVALID. On any failure stay in recovery, without erasing it.
        (void)esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    return streak;
}
