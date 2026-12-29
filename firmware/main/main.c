// FastOTA demo. No Wi-Fi, no data partition for staging, no automatic consent.
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "fastota.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#ifdef CONFIG_FASTOTA_USB_COMMAND
#include <unistd.h>
#include "fbl_command.h"
#endif

static int64_t milliseconds(void) { return esp_timer_get_time() / 1000; }
static bool down(void) { return !gpio_get_level(CONFIG_FASTOTA_BUTTON); }
static bool recovery;

#ifndef CONFIG_FASTOTA_DEDICATED
#include "fastota_health.h"

#ifdef CONFIG_FASTOTA_USB_COMMAND
// The stock USB Serial/JTAG VFS reads one byte without blocking. Bound
// polling work so a continuous stream cannot starve the physical button.
static bool console_request(void) {
    static uint8_t matched;
    uint8_t ch;
    bool request = false;
    for (int i = 0; i < 32 && read(STDIN_FILENO, &ch, 1) == 1; ++i)
        request |= fbl_command_byte(&matched, ch);
    return request;
}
#endif
#endif

static void maintenance(void) {
#if defined(CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE) || defined(CONFIG_BT_NIMBLE_NVS_PERSIST)
    ESP_ERROR_CHECK(nvs_flash_init());
#endif
    if (!fastota_start()) {
        if (recovery) {
            puts("FastOTA recovery unavailable. Use wired recovery.");
            fflush(stdout);
            // Do not keep restarting a quarantined app if BLE cannot start.
            for (;;) {
                ESP_ERROR_CHECK(esp_task_wdt_reset());
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        }
        puts("FastOTA unavailable, returning to the application");
        esp_restart();
    }
    printf("FastOTA FBL %s. Compare SHA-256. Tap the button to approve. Hold to cancel.\n",
           CONFIG_FASTOTA_NAME);
    uint8_t last = 255, shown[32] = {0};
    int64_t pressed = -1, released = -1, idle = milliseconds();
    bool armed = false;
    for (;;) {
        fastota_poll();
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        uint8_t status[20], digest[32];
        fastota_snapshot(status, digest);
        uint8_t state = status[1];
        int64_t now = milliseconds();
        if (last != state || (state == FASTOTA_CONFIRM && memcmp(shown, digest, sizeof shown))) {
            last = state;
            pressed = released = -1;
            armed = false;
            idle = now;
            printf("FastOTA state=%u error=%u slot=%u\n", state, status[2], status[18]);
            if (state == FASTOTA_CONFIRM) {
                memcpy(shown, digest, sizeof shown);
#ifdef CONFIG_FASTOTA_PREERASE_ON_HANDSHAKE
                if (!recovery && fastota_preerase(shown))
                    puts("PE01: erasing inactive image while awaiting approval");
#endif
                printf("FastOTA CONFIRM ");
                for (int i = 0; i < 8; ++i)
                    printf("%02X", digest[i]);
                puts("");
            }
            fflush(stdout);
        }
        if (!recovery && (state == FASTOTA_IDLE || state == FASTOTA_ERROR) && now - idle > 120000)
            esp_restart();
        if (down()) {
            released = -1;
            if (armed && pressed < 0)
                pressed = now;
            if (pressed >= 0 && now - pressed >= 1200 && state != FASTOTA_READY) {
                if (!recovery && (state == FASTOTA_IDLE || state == FASTOTA_ERROR))
                    esp_restart();
                fastota_cancel();
                armed = false;
                pressed = -1;
            }
        } else {
            if (released < 0)
                released = now;
            if (now - released >= 35) {
                if (state == FASTOTA_CONFIRM && pressed >= 0 && released - pressed >= 40 &&
                    released - pressed < 1200)
                    (void)fastota_approve(shown);
                armed = true;
                pressed = -1;
            }
        }
        vTaskDelay(state == FASTOTA_RECEIVE ? 1 : pdMS_TO_TICKS(4));
    }
}

void app_main(void) {
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    // Products register fastota_set_guard() here on EVERY boot, including
    // recovery. Keep the signal source available while running the loader.
    // See examples/conditions/vehicle_guard.h. This demo has no vehicle bus.
#ifndef CONFIG_FASTOTA_DEDICATED
    unsigned resets = fastota_watchdog_boot();
    recovery = resets >= FASTOTA_WATCHDOG_LIMIT;
    if (resets)
        printf("FastOTA watchdog %u/%u%s\n", resets, FASTOTA_WATCHDOG_LIMIT,
               recovery ? " no usable fallback, recovery only" : "");
#endif
    gpio_config_t pin = {.pin_bit_mask = 1ULL << CONFIG_FASTOTA_BUTTON, .mode = GPIO_MODE_INPUT,
                         .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_DISABLE};
    ESP_ERROR_CHECK(gpio_config(&pin));
#ifdef CONFIG_FASTOTA_DEDICATED
    // The ESP-IDF bootloader selected TEST. The application is never erased
    // until a client supplies a digest and a fresh local press approves it.
    maintenance();
#else
    bool requested = fastota_take_request();
    if (recovery)
        maintenance();
    check_boot();
    if (requested)
        maintenance();
    printf("FastOTA app %s %s. Hold GPIO %d low for 1.2 s, then release.\n",
           esp_app_get_description()->version, esp_ota_get_running_partition()->label, CONFIG_FASTOTA_BUTTON);
#ifdef CONFIG_FASTOTA_USB_COMMAND
    puts("FastOTA USB: type fbl and press Enter for maintenance.");
#endif
    fflush(stdout);
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
#if defined(CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE) || defined(CONFIG_BT_NIMBLE_NVS_PERSIST)
    ESP_ERROR_CHECK(nvs_flash_init());
#endif
    if (!fastota_start_listener())
        puts("Signed listener unavailable. Use local entry.");
#endif
    int64_t began = -1;
    for (;;) {
        ESP_ERROR_CHECK(esp_task_wdt_reset());
#ifdef CONFIG_FASTOTA_SIGNED_ENTRY
        fastota_poll_listener();
#endif
        bool enter = false;
#ifdef CONFIG_FASTOTA_USB_COMMAND
        enter = console_request();
#endif
        if (down()) {
            if (began < 0)
                began = milliseconds();
        } else {
            if (enter || (began >= 0 && milliseconds() - began >= 1200)) {
                vTaskDelay(pdMS_TO_TICKS(40));
                if (!down() && !fastota_enter_fbl())
                    puts("FastOTA entry refused. Check operating conditions, slot and trial state.");
            }
            began = -1;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
#endif
}
