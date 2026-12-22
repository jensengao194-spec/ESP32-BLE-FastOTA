set(receiver "../../../firmware/components/fastota")
idf_component_register(SRCS main.c "${receiver}/fastota_watchdog.c"
                       INCLUDE_DIRS "../../../firmware/common" "${receiver}/include"
                       PRIV_REQUIRES app_update esp_partition esp_system esp_app_format)
