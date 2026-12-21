idf_component_register(SRCS main.c INCLUDE_DIRS "../common" PRIV_REQUIRES fastota esp_driver_gpio esp_timer
                       app_update esp_partition nvs_flash esp_system esp_app_format)
