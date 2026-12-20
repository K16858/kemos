#pragma once

#include <cstdint>

constexpr int kMaxBlockDevices = 32;

// read/write return false on failure. buf must hold count * sector_size bytes.
// A write may stay in the device's volatile cache until flush returns true;
// flush is null on devices whose writes are durable when they complete.
struct BlockDevice {
  const char* name;
  uint32_t sector_size;
  uint64_t sector_count;
  bool (*read)(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf);
  bool (*write)(BlockDevice* dev, uint64_t lba, uint32_t count,
                const void* buf);
  void* ctx;
  bool (*flush)(BlockDevice* dev) = nullptr;
  const char* model = nullptr;
};

bool FlushBlockDevice(BlockDevice* dev);

bool RegisterBlockDevice(BlockDevice* dev);
void UnregisterBlockDevice(BlockDevice* dev);
int BlockDeviceCount();
BlockDevice* BlockDeviceAt(int index);
BlockDevice* FindBlockDevice(const char* name);
