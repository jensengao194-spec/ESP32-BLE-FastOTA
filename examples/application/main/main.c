// Application for the dedicated TEST-partition loader. No Bluetooth stack.
#include "fastota_health.h"
void app_main(void) {
    check_boot();
    printf("Application %s, active slot %s. Reset with the FBL entry pin held low to update.\n",
           esp_app_get_description()->version, esp_ota_get_running_partition()->label);
}
