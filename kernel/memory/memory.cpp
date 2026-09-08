#include "memory/memory.hpp"

namespace {

alignas(16) uint8_t g_buffer[4096 * 4];
MemoryMap g_map{};
bool g_ready = false;

}  // namespace

void InitializeMemoryMap(const MemoryMap& map) {
  if (map.buffer == nullptr || map.map_size > sizeof(g_buffer)) {
    g_ready = false;
    return;
  }

  const uint8_t* src = static_cast<const uint8_t*>(map.buffer);
  for (uint64_t i = 0; i < map.map_size; ++i) {
    g_buffer[i] = src[i];
  }

  g_map = map;
  g_map.buffer = g_buffer;
  g_map.buffer_size = sizeof(g_buffer);
  g_ready = true;
}

const MemoryMap* GetMemoryMap() {
  if (!g_ready) {
    return nullptr;
  }
  return &g_map;
}

const char* MemoryTypeName(uint32_t type) {
  switch (type) {
    case 0:
      return "reserved";
    case 1:
      return "loader_code";
    case 2:
      return "loader_data";
    case 3:
      return "bs_code";
    case 4:
      return "bs_data";
    case 5:
      return "rt_code";
    case 6:
      return "rt_data";
    case 7:
      return "conventional";
    case 8:
      return "unusable";
    case 9:
      return "acpi_reclaim";
    case 10:
      return "acpi_nvs";
    case 11:
      return "mmio";
    case 12:
      return "mmio_port";
    case 13:
      return "pal";
    case 14:
      return "persistent";
    default:
      return "unknown";
  }
}
