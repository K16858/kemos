#pragma once

#include <cstddef>
#include <cstdint>

// Big-endian (network order) accessors and small byte helpers.
inline void NetPut16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

inline uint16_t NetGet16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] << 8 | p[1]);
}

inline void NetPut32(uint8_t* p, uint32_t v) {
  NetPut16(p, static_cast<uint16_t>(v >> 16));
  NetPut16(p + 2, static_cast<uint16_t>(v));
}

inline uint32_t NetGet32(const uint8_t* p) {
  return static_cast<uint32_t>(NetGet16(p)) << 16 | NetGet16(p + 2);
}

inline void NetCopy(uint8_t* dst, const uint8_t* src, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    dst[i] = src[i];
  }
}

inline bool NetEqual(const uint8_t* a, const uint8_t* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

// Dotted-decimal text, out needs 16 bytes.
inline void FormatIp(const uint8_t ip[4], char out[16]) {
  int n = 0;
  for (int i = 0; i < 4; ++i) {
    if (i > 0) {
      out[n++] = '.';
    }
    if (ip[i] >= 100) {
      out[n++] = static_cast<char>('0' + ip[i] / 100);
    }
    if (ip[i] >= 10) {
      out[n++] = static_cast<char>('0' + ip[i] / 10 % 10);
    }
    out[n++] = static_cast<char>('0' + ip[i] % 10);
  }
  out[n] = '\0';
}

// Strict a.b.c.d (decimal octets, nothing after).
inline bool ParseIp(const char* s, uint8_t ip[4]) {
  for (int i = 0; i < 4; ++i) {
    if (*s < '0' || *s > '9') {
      return false;
    }
    unsigned v = 0;
    while (*s >= '0' && *s <= '9') {
      v = v * 10 + static_cast<unsigned>(*s++ - '0');
      if (v > 255) {
        return false;
      }
    }
    ip[i] = static_cast<uint8_t>(v);
    if (i < 3 && *s++ != '.') {
      return false;
    }
  }
  return *s == '\0';
}
