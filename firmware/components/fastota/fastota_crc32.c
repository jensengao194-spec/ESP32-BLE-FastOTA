// Same IEEE CRC32 parameters as XZ Embedded. No per-transfer table.
#include "esp_rom_crc.h"
#include "xz/xz.h"

void xz_crc32_init(void) {}

uint32_t xz_crc32(const uint8_t *buf, size_t size, uint32_t crc) {
    return esp_rom_crc32_le(crc, buf, size);
}
