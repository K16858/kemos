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
