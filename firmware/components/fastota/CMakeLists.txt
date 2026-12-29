set(sources fastota.c fastota_watchdog.c)
if(CONFIG_FASTOTA_XZ)
    list(APPEND sources xz/xz_dec_lzma2.c xz/xz_dec_stream.c fastota_crc32.c)
endif()
idf_component_register(SRCS ${sources}
                       INCLUDE_DIRS include
                       PRIV_REQUIRES bt spi_flash esp_rom esp_timer app_update esp_partition mbedtls esp_system esp_app_format)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
if(CONFIG_FASTOTA_XZ)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE XZ_DEC_PREALLOC)
    set_source_files_properties(xz/xz_dec_lzma2.c PROPERTIES COMPILE_OPTIONS "-O3")
endif()
