// Application for the dedicated TEST-partition loader. No Bluetooth stack.
#include "fastota_health.h"
#include "fastota_watchdog.h"
#include "esp_task_wdt.h"
void app_main(void) {
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    if (fastota_watchdog_boot() >= FASTOTA_WATCHDOG_LIMIT) {
        puts("FastOTA recovery only. Hold GPIO3 low across reset for 2 s for the TEST loader.");
        ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));
        return;
    }
    check_boot();
    printf("Application %s, active slot %s. Reset with the FBL entry pin held low to update.\n",
           esp_app_get_description()->version, esp_ota_get_running_partition()->label);
    ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));
}
