#include "block/block.hpp"

namespace {

BlockDevice* g_devices[kMaxBlockDevices];
int g_count = 0;

bool NameEq(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

}  // namespace

bool RegisterBlockDevice(BlockDevice* dev) {
  if (g_count >= kMaxBlockDevices) {
    return false;
  }
  g_devices[g_count++] = dev;
  return true;
}

void UnregisterBlockDevice(BlockDevice* dev) {
  for (int i = 0; i < g_count; ++i) {
    if (g_devices[i] == dev) {
      for (int j = i + 1; j < g_count; ++j) {
        g_devices[j - 1] = g_devices[j];
      }
      --g_count;
      return;
    }
  }
}

int BlockDeviceCount() { return g_count; }

BlockDevice* BlockDeviceAt(int index) { return g_devices[index]; }

BlockDevice* FindBlockDevice(const char* name) {
  for (int i = 0; i < g_count; ++i) {
    if (NameEq(g_devices[i]->name, name)) {
      return g_devices[i];
    }
  }
  return nullptr;
}

bool FlushBlockDevice(BlockDevice* dev) {
  return dev->flush == nullptr || dev->flush(dev);
}
