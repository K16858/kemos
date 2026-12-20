#include "memory/paging.hpp"

#include <new>

#include "interrupt/asmfunc.h"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"

extern "C" void* memcpy(void*, const void*, size_t);

namespace {

constexpr uint64_t kHugePageSize = 2ull * 1024 * 1024;

constexpr uint32_t kMsrPat = 0x277;
constexpr uint32_t kPatWriteCombining = 0x01;

uint64_t g_cr3 = 0;
uint64_t g_map_end = 0;
// HHDMは通常のRAM(WB)専用。MMIOはキャッシュ無効の専用窓へ順に割り当てる
uint64_t g_mmio_next = kMmioBase;

uint64_t AlignDown(uint64_t v, uint64_t unit) { return v & ~(unit - 1); }
uint64_t AlignUp(uint64_t v, uint64_t unit) {
  return (v + unit - 1) & ~(unit - 1);
}

void ClearPage(void* page) {
  uint64_t* p = static_cast<uint64_t*>(page);
  for (int i = 0; i < 512; ++i) {
    p[i] = 0;
  }
}

PageMapEntry* PhysToTable(uint64_t phys) {
  return static_cast<PageMapEntry*>(PhysToVirt(phys));
}

uint64_t NewTable() {
  const uint64_t phys = AllocPage();
  if (phys != 0) {
    ClearPage(PhysToVirt(phys));
  }
  return phys;
}

PageMapEntry* GetOrCreate(PageMapEntry* table, int index, uint64_t flags) {
  if (!table[index].Present()) {
    const uint64_t next = NewTable();
    if (next == 0) {
      return nullptr;
    }
    table[index].Set(next, kPagePresent | kPageWritable);
  }
  table[index].data |= flags & kPageUser;
  return PhysToTable(table[index].Pointer());
}

PageMapEntry* PML4Entry() {
  return PhysToTable(GetCR3() & 0x000ffffffffff000ull);
}

// 葉エントリを返す。2MiBページなら*page_sizeがkHugePageSizeになる
PageMapEntry* FindLeaf(PageMapEntry* pml4, uint64_t virt,
                       uint64_t* page_size) {
  PageMapEntry* table = pml4;
  const int indexes[2] = {PML4Index(virt), PDPTIndex(virt)};
  for (int index : indexes) {
    if (!table[index].Present()) {
      return nullptr;
    }
    table = PhysToTable(table[index].Pointer());
  }
  PageMapEntry* pd = &table[PDIndex(virt)];
  if (!pd->Present()) {
    return nullptr;
  }
  if ((pd->data & kPageHuge) != 0) {
    *page_size = kHugePageSize;
    return pd;
  }
  PageMapEntry* entry = &PhysToTable(pd->Pointer())[PTIndex(virt)];
  *page_size = kPageSize;
  return entry->Present() ? entry : nullptr;
}

void Invalidate(uint64_t virt) {
  __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

bool MapPageIn(PageMapEntry* pml4, uint64_t virt, uint64_t phys,
               uint64_t flags, bool huge) {
  PageMapEntry* table = pml4;
  const int indexes[3] = {PML4Index(virt), PDPTIndex(virt), PDIndex(virt)};
  for (int i = 0; i < (huge ? 2 : 3); ++i) {
    table = GetOrCreate(table, indexes[i], flags);
    if (table == nullptr) {
      return false;
    }
  }
  if (huge) {
    table[PDIndex(virt)].Set(phys, flags | kPagePresent | kPageHuge);
  } else {
    table[PTIndex(virt)].Set(phys, flags | kPagePresent);
  }
  return true;
}

// 物理範囲をHHDMへ2MiBページでマップする
bool MapPhysicalHuge(PageMapEntry* pml4, uint64_t start, uint64_t end) {
  for (uint64_t phys = AlignDown(start, kHugePageSize);
       phys < AlignUp(end, kHugePageSize); phys += kHugePageSize) {
    if (!MapPageIn(pml4, kPhysMapBase + phys, phys, kPageWritable, true)) {
      return false;
    }
  }
  return true;
}

// 物理範囲をHHDMへ4KiBページでマップする。マップ済みのページは飛ばす
bool MapPhysical4K(PageMapEntry* pml4, uint64_t start, uint64_t end,
                   uint64_t flags = kPageWritable) {
  for (uint64_t phys = AlignDown(start, kPageSize);
       phys < AlignUp(end, kPageSize); phys += kPageSize) {
    uint64_t size = 0;
    if (FindLeaf(pml4, kPhysMapBase + phys, &size) != nullptr) {
      continue;
    }
    if (!MapPageIn(pml4, kPhysMapBase + phys, phys, flags, false)) {
      return false;
    }
  }
  return true;
}

bool MapRamDescriptors(PageMapEntry* pml4) {
  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->descriptor_size == 0) {
    return false;
  }
  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    if (!IsRamMemoryType(desc->type)) {
      continue;
    }
    if (!MapPhysicalHuge(pml4, desc->physical_start,
                         desc->physical_start +
                             desc->number_of_pages * kPageSize)) {
      return false;
    }
  }
  return true;
}

bool MapKernelImage(PageMapEntry* pml4) {
  const uint64_t first = AlignDown(KernelFirstAddr(), kHugePageSize);
  const uint64_t last = AlignUp(KernelLastAddr(), kHugePageSize);
  for (uint64_t phys = first; phys < last; phys += kHugePageSize) {
    if (!MapPageIn(pml4, kKernelBase + phys, phys, kPageWritable, true)) {
      return false;
    }
  }
  return true;
}

bool SetupKernelPaging(const FrameBufferConfig& frame_buffer_config,
                       uint64_t rsdp_phys) {
  const uint64_t pml4_phys = NewTable();
  if (pml4_phys == 0) {
    return false;
  }
  PageMapEntry* pml4 = PhysToTable(pml4_phys);

  g_map_end = PhysicalRamEnd();
  if (!MapRamDescriptors(pml4) || !MapKernelImage(pml4) ||
      !MapPhysical4K(pml4, rsdp_phys, rsdp_phys + kPageSize)) {
    return false;
  }

  const uint64_t fb_start =
      reinterpret_cast<uint64_t>(frame_buffer_config.frame_buffer);
  const uint64_t fb_end =
      fb_start +
      static_cast<uint64_t>(frame_buffer_config.pixels_per_scan_line) *
          frame_buffer_config.vertical_resolution * 4;
  if (!MapPhysical4K(pml4, fb_start, fb_end, kPageWritable | kPagePat)) {
    return false;
  }

  // 上位半分のPDPTを全て確保しておく。プロセスのPML4へはこのエントリをコピーするので、
  // 後から上位側にPML4エントリが増えると既存プロセスに反映されなくなる
  for (int i = 256; i < 512; ++i) {
    if (pml4[i].Present()) {
      continue;
    }
    const uint64_t pdpt = NewTable();
    if (pdpt == 0) {
      return false;
    }
    pml4[i].Set(pdpt, kPagePresent | kPageWritable);
  }

  g_cr3 = pml4_phys;
  return true;
}

void EnableNoExecute() {
  uint32_t lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
  lo |= 1u << 11;
  __asm__ volatile("wrmsr" : : "c"(0xC0000080u), "a"(lo), "d"(hi));
}

// PAレジスタ4(PTEのPATビットのみ)をWCにする。他のエントリは既定のまま
void EnablePatWriteCombining() {
  uint32_t lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(kMsrPat));
  hi = (hi & ~0xffu) | kPatWriteCombining;
  __asm__ volatile("wrmsr" : : "c"(kMsrPat), "a"(lo), "d"(hi));
}

void FreeUserTables(PageMapEntry* table, int level) {
  for (int i = 0; i < 512; ++i) {
    if (!table[i].Present()) {
      continue;
    }
    const uint64_t phys = table[i].Pointer();
    if (level > 1) {
      FreeUserTables(PhysToTable(phys), level - 1);
    }
    FreePage(phys);
  }
}

}  // namespace

uint64_t PagingCR3() {
  return g_cr3;
}

uint64_t PagingMapEnd() {
  return g_map_end;
}

bool MapPage(uint64_t virt, uint64_t phys, uint64_t flags) {
  if (!MapPageIn(PML4Entry(), virt, phys, flags, false)) {
    return false;
  }
  Invalidate(virt);
  return true;
}

bool UnmapPage(uint64_t virt) {
  uint64_t size = 0;
  PageMapEntry* entry = FindLeaf(PML4Entry(), virt, &size);
  if (entry == nullptr || size != kPageSize) {
    return false;
  }
  entry->data = 0;
  Invalidate(virt);
  return true;
}

bool Translate(uint64_t virt, uint64_t* phys) {
  uint64_t size = 0;
  const PageMapEntry* entry = FindLeaf(PML4Entry(), virt, &size);
  if (entry == nullptr) {
    return false;
  }
  *phys = entry->Pointer() | (virt & (size - 1));
  return true;
}

void InitializePaging(const FrameBufferConfig& frame_buffer_config,
                      uint64_t rsdp_phys) {
  if (!SetupKernelPaging(frame_buffer_config, rsdp_phys)) {
    for (;;) {
      __asm__ volatile("cli; hlt");
    }
  }
  EnableNoExecute();
  EnablePatWriteCombining();
  LoadCR3(g_cr3);
}

void* MapMmio(uint64_t phys, uint64_t size) {
  const uint64_t offset = phys & (kPageSize - 1);
  const uint64_t start = phys - offset;
  const uint64_t length = AlignUp(offset + size, kPageSize);
  const uint64_t base = g_mmio_next;
  for (uint64_t i = 0; i < length; i += kPageSize) {
    if (!MapPage(base + i, start + i,
                 kPageCacheDisable | kPageWriteThrough | kPageWritable)) {
      return nullptr;
    }
  }
  g_mmio_next += length;
  return reinterpret_cast<void*>(base + offset);
}

AddressSpace* AddressSpaceCreate() {
  const uint64_t pml4_phys = NewTable();
  if (pml4_phys == 0) {
    return nullptr;
  }
  void* mem = KMalloc(sizeof(AddressSpace));
  if (mem == nullptr) {
    FreePage(pml4_phys);
    return nullptr;
  }
  AddressSpace* as = new (mem) AddressSpace{pml4_phys};
  PageMapEntry* pml4 = PhysToTable(pml4_phys);
  const PageMapEntry* kernel = PhysToTable(g_cr3);
  for (int i = 256; i < 512; ++i) {
    pml4[i] = kernel[i];
  }
  return as;
}

void AddressSpaceDestroy(AddressSpace* as) {
  PageMapEntry* pml4 = PhysToTable(as->pml4_phys);
  for (int i = 0; i < 256; ++i) {
    if (!pml4[i].Present()) {
      continue;
    }
    FreeUserTables(PhysToTable(pml4[i].Pointer()), 3);
    FreePage(pml4[i].Pointer());
  }
  FreePage(as->pml4_phys);
  KFree(as);
}

bool MapUserPage(AddressSpace* as, uint64_t virt, uint64_t phys,
                 uint64_t flags) {
  if (virt >= kUserSpaceEnd || (virt & (kPageSize - 1)) != 0) {
    return false;
  }
  PageMapEntry* pml4 = PhysToTable(as->pml4_phys);
  uint64_t size = 0;
  if (FindLeaf(pml4, virt, &size) != nullptr) {
    return false;
  }
  return MapPageIn(pml4, virt, phys, flags | kPageUser, false);
}

void UnmapUserPage(AddressSpace* as, uint64_t virt) {
  uint64_t size = 0;
  PageMapEntry* entry = FindLeaf(PhysToTable(as->pml4_phys), virt, &size);
  if (entry != nullptr) {
    entry->data = 0;
    Invalidate(virt);
  }
}

bool UserTranslate(const AddressSpace* as, uint64_t virt, bool write,
                   uint64_t* phys) {
  if (virt >= kUserSpaceEnd) {
    return false;
  }
  PageMapEntry* table = PhysToTable(as->pml4_phys);
  const int indexes[3] = {PML4Index(virt), PDPTIndex(virt), PDIndex(virt)};
  for (int index : indexes) {
    if (!table[index].Present() || (table[index].data & kPageUser) == 0 ||
        (table[index].data & kPageHuge) != 0) {
      return false;
    }
    table = PhysToTable(table[index].Pointer());
  }
  const PageMapEntry& leaf = table[PTIndex(virt)];
  if (!leaf.Present() || (leaf.data & kPageUser) == 0 ||
      (write && (leaf.data & kPageWritable) == 0)) {
    return false;
  }
  *phys = leaf.Pointer() | (virt & (kPageSize - 1));
  return true;
}

bool UserCopy(const AddressSpace* as, uint64_t user_addr, void* kernel_buf,
              size_t len, bool to_user) {
  if (len > kUserSpaceEnd || user_addr > kUserSpaceEnd - len) {
    return false;
  }
  uint8_t* kernel = static_cast<uint8_t*>(kernel_buf);
  while (len > 0) {
    uint64_t phys;
    if (!UserTranslate(as, user_addr, to_user, &phys)) {
      return false;
    }
    size_t chunk = kPageSize - (user_addr & (kPageSize - 1));
    if (chunk > len) {
      chunk = len;
    }
    void* frame = PhysToVirt(phys);
    if (to_user) {
      memcpy(frame, kernel, chunk);
    } else {
      memcpy(kernel, frame, chunk);
    }
    user_addr += chunk;
    kernel += chunk;
    len -= chunk;
  }
  return true;
}
