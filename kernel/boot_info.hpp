#pragma once

#include <stdint.h>

#include "graphics/frame_buffer_config.hpp"
#include "memory/memory_map.hpp"

#define KEMOS_HHDM_BASE 0xffff800000000000ull
#define KEMOS_KERNEL_BASE 0xffffffff80000000ull

struct BootFile {
  uint64_t phys;
  uint64_t size;
};

struct BootInfo {
  struct FrameBufferConfig frame_buffer_config;
  struct MemoryMap memory_map;
  uint64_t kernel_first;
  uint64_t kernel_last;
  uint64_t acpi_rsdp;
  uint64_t boot_mem_first;
  uint64_t boot_mem_last;
  struct BootFile kernel_file;
  struct BootFile loader_file;
  struct BootFile sdk_file;
  uint64_t live;  // 1 when booted from live media (\kemos-live exists)
  uint8_t boot_partition_guid[16];  // GPT unique GUID of the boot volume, zero if unknown
};
