#if !defined(BOOTLOADER_BUILD) && defined(CONFIG_IDF_TARGET_ESP32C3) && defined(CONFIG_FASTOTA_RV_BULK) && \
    !defined(CONFIG_SECURE_BOOT) && !defined(CONFIG_SECURE_SIGNED_ON_UPDATE) && \
    !defined(CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT) && !defined(CONFIG_SECURE_FLASH_ENC_ENABLED) && \
    !defined(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK)
    /* Same mapped source, same first XOR and same SHA call for each 1024-byte
     * group. Fold every remaining word before the next group. Keep the SDK
     * loop below for non-verification and unsupported modes. */
    if (!segment_data->do_load && segment_data->checksum != NULL &&
        segment_data->sha_handle != NULL && (data_len & 3u) == 0) {
        for (size_t i = 0; i < data_len; i += 1024) {
            const size_t bytes = MIN(1024u, data_len - i);
            const uint32_t *p = src + i / 4;
            *segment_data->checksum ^= p[0];
            bootloader_sha256_data(segment_data->sha_handle, p, bytes);
            uint32_t sum = *segment_data->checksum;
            const size_t words = bytes / 4;
            size_t j = 1;
            for (; j + 8 <= words; j += 8) {
                sum ^= p[j] ^ p[j + 1] ^ p[j + 2] ^ p[j + 3];
                sum ^= p[j + 4] ^ p[j + 5] ^ p[j + 6] ^ p[j + 7];
            }
            for (; j < words; ++j) {
                sum ^= p[j];
            }
            *segment_data->checksum = sum;
        }
    } else
#endif
