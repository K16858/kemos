#pragma once

#include "memory/memory_map.hpp"

constexpr unsigned long long kPageSize = 4096;

// total_ram = usable + acpi + runtime. reserved is address space that is not
// RAM (reserved/unusable/pal descriptors) and is excluded from total_ram.
struct MemoryMapSummary {
  unsigned long long total_ram;
  unsigned long long usable;
  unsigned long long reserved;
  unsigned long long acpi;
  unsigned long long runtime;
  unsigned descriptors;
};

void InitializeMemoryMap(const MemoryMap& map);
void SetKernelRange(unsigned long long first, unsigned long long last);
unsigned long long KernelFirstAddr();
unsigned long long KernelLastAddr();
const MemoryMap* GetMemoryMap();
bool SummarizeMemoryMap(MemoryMapSummary* out);
bool IsUsableMemoryType(uint32_t type);
const char* MemoryTypeName(uint32_t type);
