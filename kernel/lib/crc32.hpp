#pragma once

#include <cstddef>
#include <cstdint>

// Starts from ~0 and returns the raw register; Crc32 inverts the result.
uint32_t Crc32Update(uint32_t crc, const uint8_t* data, size_t n);

inline uint32_t Crc32(const uint8_t* data, size_t n) {
  return ~Crc32Update(~0u, data, n);
}
