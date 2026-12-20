#include "memory/memory.hpp"

namespace {

alignas(16) uint8_t g_buffer[4096 * 4];
MemoryMap g_map{};
bool g_ready = false;
unsigned long long g_kernel_first = 0;
unsigned long long g_kernel_last = 0;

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

void SetKernelRange(unsigned long long first, unsigned long long last) {
  g_kernel_first = first;
  g_kernel_last = last;
}

unsigned long long KernelFirstAddr() {
  return g_kernel_first;
}

unsigned long long KernelLastAddr() {
  return g_kernel_last;
}

const MemoryMap* GetMemoryMap() {
  if (!g_ready) {
    return nullptr;
  }
  return &g_map;
}

enum {
  kEfiReserved = 0,
  kEfiLoaderCode = 1,
  kEfiLoaderData = 2,
  kEfiBootServicesCode = 3,
  kEfiBootServicesData = 4,
  kEfiRuntimeServicesCode = 5,
  kEfiRuntimeServicesData = 6,
  kEfiConventionalMemory = 7,
  kEfiUnusableMemory = 8,
  kEfiACPIReclaimMemory = 9,
  kEfiACPIMemoryNVS = 10,
  kEfiMemoryMappedIO = 11,
  kEfiMemoryMappedIOPortSpace = 12,
  kEfiPalCode = 13,
  kEfiPersistentMemory = 14,
};

bool IsUsableMemoryType(uint32_t type) {
  switch (type) {
    case kEfiLoaderCode:
    case kEfiLoaderData:
    case kEfiBootServicesCode:
    case kEfiBootServicesData:
    case kEfiConventionalMemory:
      return true;
    default:
      return false;
  }
}

bool IsRamMemoryType(uint32_t type) {
  switch (type) {
    case kEfiReserved:
    case kEfiUnusableMemory:
    case kEfiMemoryMappedIO:
    case kEfiMemoryMappedIOPortSpace:
    case kEfiPalCode:
    case kEfiPersistentMemory:
      return false;
    default:
      return true;
  }
}

bool SummarizeMemoryMap(MemoryMapSummary* out) {
  if (out == nullptr) {
    return false;
  }
  *out = MemoryMapSummary{};

  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->buffer == nullptr || map->descriptor_size == 0) {
    return false;
  }

  const unsigned long long ram_end = PhysicalRamEnd();
  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  unsigned i = 0;
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size, ++i) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    const unsigned long long bytes = desc->number_of_pages * kPageSize;
    switch (desc->type) {
      case kEfiACPIReclaimMemory:
      case kEfiACPIMemoryNVS:
        out->acpi += bytes;
        out->total_ram += bytes;
        break;
      case kEfiRuntimeServicesCode:
      case kEfiRuntimeServicesData:
        out->runtime += bytes;
        out->total_ram += bytes;
        break;
      case kEfiReserved:
      case kEfiUnusableMemory:
      case kEfiPalCode:
        if (desc->physical_start < ram_end) {
          out->reserved += bytes;
        }
        break;
      case kEfiMemoryMappedIO:
      case kEfiMemoryMappedIOPortSpace:
      case kEfiPersistentMemory:
        break;
      default:
        out->usable += bytes;
        out->total_ram += bytes;
        break;
    }
  }
  out->descriptors = i;
  return true;
}

unsigned long long PhysicalRamEnd() {
  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->descriptor_size == 0) {
    return 0;
  }
  unsigned long long end = 0;
  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    if (!IsRamMemoryType(desc->type)) {
      continue;
    }
    const unsigned long long desc_end =
        desc->physical_start + desc->number_of_pages * kPageSize;
    if (desc_end > end) {
      end = desc_end;
    }
  }
  return end;
}

const char* MemoryTypeName(uint32_t type) {
  switch (type) {
    case kEfiReserved:
      return "reserved";
    case kEfiLoaderCode:
      return "loader_code";
    case kEfiLoaderData:
      return "loader_data";
    case kEfiBootServicesCode:
      return "bs_code";
    case kEfiBootServicesData:
      return "bs_data";
    case kEfiRuntimeServicesCode:
      return "rt_code";
    case kEfiRuntimeServicesData:
      return "rt_data";
    case kEfiConventionalMemory:
      return "conventional";
    case kEfiUnusableMemory:
      return "unusable";
    case kEfiACPIReclaimMemory:
      return "acpi_reclaim";
    case kEfiACPIMemoryNVS:
      return "acpi_nvs";
    case kEfiMemoryMappedIO:
      return "mmio";
    case kEfiMemoryMappedIOPortSpace:
      return "mmio_port";
    case kEfiPalCode:
      return "pal";
    case kEfiPersistentMemory:
      return "persistent";
    default:
      return "unknown";
  }
}
