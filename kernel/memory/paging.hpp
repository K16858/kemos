#pragma once

#include <cstdint>

#include "graphics/frame_buffer_config.hpp"

constexpr uint64_t kPagePresent = 1ull;
constexpr uint64_t kPageWritable = 1ull << 1;

struct PageMapEntry {
  uint64_t data;

  void Set(uint64_t phys_addr, uint64_t flags) {
    data = (phys_addr & 0x000ffffffffff000ull) | flags;
  }

  uint64_t Pointer() const { return data & 0x000ffffffffff000ull; }

  bool Present() const { return (data & kPagePresent) != 0; }
};

inline int PML4Index(uint64_t addr) { return static_cast<int>((addr >> 39) & 0x1ff); }
inline int PDPTIndex(uint64_t addr) { return static_cast<int>((addr >> 30) & 0x1ff); }
inline int PDIndex(uint64_t addr) { return static_cast<int>((addr >> 21) & 0x1ff); }
inline int PTIndex(uint64_t addr) { return static_cast<int>((addr >> 12) & 0x1ff); }

void InitializePaging(const FrameBufferConfig& frame_buffer_config);
uint64_t PagingCR3();
uint64_t PagingMapEnd();
bool MapIdentityRange(uint64_t start, uint64_t end);
