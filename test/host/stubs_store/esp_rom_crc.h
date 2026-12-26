// Host stand-in for the ROM CRC32 (store_test only): the usual little-endian
// CRC32 (as esp_rom_crc32_le with 0 to start).
#pragma once
#include <cstddef>
#include <cstdint>
inline uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* buf, uint32_t len) {
  crc = ~crc;
  for (uint32_t i = 0; i < len; ++i) {
    crc ^= buf[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
