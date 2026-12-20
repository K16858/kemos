#pragma once

#include "boot_info.hpp"
#include "memory/memory_map.hpp"

constexpr unsigned long long kPageSize = 4096;

// 物理アドレスと仮想アドレスの対応を知っているのはここだけ
constexpr unsigned long long kPhysMapBase = KEMOS_HHDM_BASE;
constexpr unsigned long long kKernelBase = KEMOS_KERNEL_BASE;
constexpr unsigned long long kMmioBase = 0xffffff0000000000ull;
// タスクのカーネルスタック専用の窓。各スロットの最下位ページはマップしないガード
constexpr unsigned long long kStackRegionBase = 0xfffffe0000000000ull;

inline void* PhysToVirt(unsigned long long phys) {
  return reinterpret_cast<void*>(phys + kPhysMapBase);
}

inline unsigned long long VirtToPhys(const void* virt) {
  return reinterpret_cast<unsigned long long>(virt) - kPhysMapBase;
}

// total_ram = usable + acpi + runtime. reserved is address space that is not
// RAM (reserved/unusable/pal descriptors below the end of RAM) and is
// excluded from total_ram.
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
bool IsRamMemoryType(uint32_t type);
unsigned long long PhysicalRamEnd();
const MemoryMap* GetMemoryMap();
bool SummarizeMemoryMap(MemoryMapSummary* out);
bool IsUsableMemoryType(uint32_t type);
const char* MemoryTypeName(uint32_t type);
