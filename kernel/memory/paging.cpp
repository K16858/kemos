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

PageMapEntry* PhysToTable(uint64_t phys) {
  return reinterpret_cast<PageMapEntry*>(phys);
}

PageMapEntry* GetOrCreate(PageMapEntry* table, int index, uint64_t flags) {
  if (!table[index].Present()) {
    PageMapEntry* next = NewTable();
    if (next == nullptr) {
      return nullptr;
    }
    table[index].Set(reinterpret_cast<uint64_t>(next),
                      kPagePresent | kPageWritable);
  }
  table[index].data |= flags & kPageUser;
  return PhysToTable(table[index].Pointer());
}

PageMapEntry* PML4Entry() {
  return PhysToTable(GetCR3() & 0x000ffffffffff000ull);
}

PageMapEntry* FindEntry(uint64_t virt) {
  PageMapEntry* table = PML4Entry();
  const int indexes[3] = {PML4Index(virt), PDPTIndex(virt), PDIndex(virt)};
  for (int index : indexes) {
    if (!table[index].Present()) {
      return nullptr;
    }
    table = PhysToTable(table[index].Pointer());
  }
  PageMapEntry* entry = &table[PTIndex(virt)];
  return entry->Present() ? entry : nullptr;
}

void Invalidate(uint64_t virt) {
  __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

bool MapPageIn(PageMapEntry* pml4, uint64_t virt, uint64_t phys,
               uint64_t flags) {
  PageMapEntry* table = pml4;
  const int indexes[3] = {PML4Index(virt), PDPTIndex(virt), PDIndex(virt)};
  for (int index : indexes) {
    table = GetOrCreate(table, index, flags);
    if (table == nullptr) {
      return false;
    }
  }
  table[PTIndex(virt)].Set(phys, flags | kPagePresent);
  return true;
}

bool MapRange4K(PageMapEntry* pml4, uint64_t start, uint64_t end) {
  start &= ~(kPageSize - 1);
  end = (end + kPageSize - 1) & ~(kPageSize - 1);
  for (uint64_t addr = start; addr < end; addr += kPageSize) {
    if (!MapPageIn(pml4, addr, addr, kPageWritable)) {
      return false;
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

bool MapPage(uint64_t virt, uint64_t phys, uint64_t flags) {
  if (!MapPageIn(PML4Entry(), virt, phys, flags)) {
    return false;
  }
  Invalidate(virt);
  return true;
}

bool UnmapPage(uint64_t virt) {
  PageMapEntry* entry = FindEntry(virt);
  if (entry == nullptr) {
    return false;
  }
  entry->data = 0;
  Invalidate(virt);
  return true;
}

bool Translate(uint64_t virt, uint64_t* phys) {
  const PageMapEntry* entry = FindEntry(virt);
  if (entry == nullptr) {
    return false;
  }
  *phys = entry->Pointer() | (virt & (kPageSize - 1));
  return true;
}

void InitializePaging(const FrameBufferConfig& frame_buffer_config) {
  if (!SetupIdentityPaging(frame_buffer_config)) {
    return;
  }
  LoadCR3(g_cr3);
}

bool MapIdentityRange(uint64_t start, uint64_t end) {
  return MapRange4K(PML4Entry(), start, end);
}

void* MapMmio(uint64_t phys, uint64_t size) {
  const uint64_t start = phys & ~(kPageSize - 1);
  const uint64_t end = (phys + size + kPageSize - 1) & ~(kPageSize - 1);
  for (uint64_t addr = start; addr < end; addr += kPageSize) {
    if (!MapPage(addr, addr,
                 kPageCacheDisable | kPageWriteThrough | kPageWritable)) {
      return nullptr;
    }
  }
  return reinterpret_cast<void*>(phys);
}
