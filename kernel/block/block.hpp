#pragma once

#include <cstdint>

constexpr int kMaxBlockDevices = 32;

// read/write return false on failure. buf must hold count * sector_size bytes.
struct BlockDevice {
  const char* name;
  uint32_t sector_size;
  uint64_t sector_count;
  bool (*read)(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf);
  bool (*write)(BlockDevice* dev, uint64_t lba, uint32_t count,
                const void* buf);
  void* ctx;
};

bool RegisterBlockDevice(BlockDevice* dev);
void UnregisterBlockDevice(BlockDevice* dev);
int BlockDeviceCount();
BlockDevice* BlockDeviceAt(int index);
BlockDevice* FindBlockDevice(const char* name);
