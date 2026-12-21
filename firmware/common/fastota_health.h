#pragma once
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Replace this demo test with actual application health checks. Do not confirm
// a trial in the FBL. Give a failed trial a chance to roll back first.
static void check_boot(void) {
    const esp_partition_t *part = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(part, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY)
        return;
    esp_app_desc_t desc;
    bool healthy = esp_ota_get_partition_description(part, &desc) == ESP_OK &&
                   !memcmp(desc.app_elf_sha256, esp_app_get_description()->app_elf_sha256, 32);
    for (int i = 0; healthy && i < 30; ++i) {
        vTaskDelay(pdMS_TO_TICKS(50));
        healthy = esp_get_free_heap_size() > 32768;
    }
    if (!healthy || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
        esp_ota_mark_app_invalid_rollback_and_reboot();
        esp_restart();
    }
    printf("FastOTA VALID %s\n", part->label);
}
