#include "memory/paging.hpp"

#include "interrupt/asmfunc.h"
#include "memory/frame.hpp"
#include "memory/memory.hpp"

namespace {

uint64_t g_cr3 = 0;
uint64_t g_map_end = 0;

void ClearPage(void* page) {
  uint64_t* p = static_cast<uint64_t*>(page);
  for (int i = 0; i < 512; ++i) {
    p[i] = 0;
  }
}

PageMapEntry* NewTable() {
  void* page = AllocPage();
  if (page == nullptr) {
    return nullptr;
  }
  ClearPage(page);
  return static_cast<PageMapEntry*>(page);
}

PageMapEntry* GetOrCreate(PageMapEntry* table, int index) {
  if (!table[index].Present()) {
    PageMapEntry* next = NewTable();
    if (next == nullptr) {
      return nullptr;
    }
    table[index].Set(reinterpret_cast<uint64_t>(next),
                      kPagePresent | kPageWritable);
  }
  return reinterpret_cast<PageMapEntry*>(table[index].Pointer());
}

bool MapRange4K(PageMapEntry* pml4, uint64_t start, uint64_t end) {
  start &= ~(kPageSize - 1);
  end = (end + kPageSize - 1) & ~(kPageSize - 1);
  for (uint64_t addr = start; addr < end; ) {
    PageMapEntry* pdpt = GetOrCreate(pml4, PML4Index(addr));
    if (pdpt == nullptr) {
      return false;
    }
    PageMapEntry* pd = GetOrCreate(pdpt, PDPTIndex(addr));
    if (pd == nullptr) {
      return false;
    }
    PageMapEntry* pt = GetOrCreate(pd, PDIndex(addr));
    if (pt == nullptr) {
      return false;
    }

    int idx = PTIndex(addr);
    while (idx < 512 && addr < end) {
      pt[idx].Set(addr, kPagePresent | kPageWritable);
      ++idx;
      addr += kPageSize;
    }
  }
  return true;
}

bool FindPhysicalMapEnd() {
  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->buffer == nullptr || map->descriptor_size == 0) {
    return false;
  }

  uint64_t end = 0;
  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    if (!IsUsableMemoryType(desc->type)) {
      continue;
    }
    const uint64_t desc_end =
        desc->physical_start + desc->number_of_pages * kPageSize;
    if (desc_end > end) {
      end = desc_end;
    }
  }
  g_map_end = end;
  return end != 0;
}

bool SetupIdentityPaging(const FrameBufferConfig& frame_buffer_config) {
  PageMapEntry* pml4 = NewTable();
  if (pml4 == nullptr) {
    return false;
  }

  if (!FindPhysicalMapEnd()) {
    return false;
  }
  if (!MapRange4K(pml4, 0, g_map_end)) {
    return false;
  }

  const uint64_t fb_start =
      reinterpret_cast<uint64_t>(frame_buffer_config.frame_buffer);
  const uint64_t fb_end =
      fb_start +
      static_cast<uint64_t>(frame_buffer_config.pixels_per_scan_line) *
          frame_buffer_config.vertical_resolution * 4;
  if (fb_end > fb_start) {
    if (!MapRange4K(pml4, fb_start, fb_end)) {
      return false;
    }
  }

  g_cr3 = reinterpret_cast<uint64_t>(pml4);
  return true;
}

}  // namespace

uint64_t PagingCR3() {
  return g_cr3;
}

uint64_t PagingMapEnd() {
  return g_map_end;
}

void InitializePaging(const FrameBufferConfig& frame_buffer_config) {
  if (!SetupIdentityPaging(frame_buffer_config)) {
    return;
  }
  LoadCR3(g_cr3);
}

bool MapIdentityRange(uint64_t start, uint64_t end) {
  if (!MapRange4K(reinterpret_cast<PageMapEntry*>(g_cr3), start, end)) {
    return false;
  }
  LoadCR3(g_cr3);
  return true;
}
