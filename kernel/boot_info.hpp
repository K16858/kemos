#pragma once

#include <stdint.h>

#include "graphics/frame_buffer_config.hpp"
#include "memory/memory_map.hpp"

struct BootInfo {
  struct FrameBufferConfig frame_buffer_config;
  struct MemoryMap memory_map;
  uint64_t kernel_first;
  uint64_t kernel_last;
  uint64_t acpi_rsdp;
};
