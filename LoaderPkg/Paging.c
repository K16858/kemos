#include "Paging.h"

#include <Library/BaseMemoryLib.h>

#define PTE_PRESENT 0x1ull
#define PTE_WRITABLE 0x2ull
#define PTE_HUGE 0x80ull
#define PTE_ADDR_MASK 0x000ffffffffff000ull

static BOOLEAN IsRamType(UINT32 type) {
  switch (type) {
  case EfiReservedMemoryType:
  case EfiUnusableMemory:
  case EfiMemoryMappedIO:
  case EfiMemoryMappedIOPortSpace:
  case EfiPalCode:
  case EfiPersistentMemory:
    return FALSE;
  default:
    return TRUE;
  }
}

UINT64 CalcRamEnd(const struct MemoryMap *map) {
  UINT64 end = 0;
  for (UINT64 off = 0; off < map->map_size; off += map->descriptor_size) {
    const EFI_MEMORY_DESCRIPTOR *desc =
        (const EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map->buffer + off);
    if (!IsRamType(desc->Type)) {
      continue;
    }
    UINT64 desc_end = desc->PhysicalStart + desc->NumberOfPages * PAGE_SIZE;
    if (desc_end > end) {
      end = desc_end;
    }
  }
  return end;
}

// PML4, PDPT 3枚(低位・HHDM・カーネル), 低位とHHDMのPD, カーネルのPD
UINTN CountPageTablePages(UINT64 ram_end) {
  UINTN gib = (ram_end + 0x3fffffffull) >> 30;
  return 1 + 3 + 2 * gib + 1;
}

void InitPageTableBuilder(struct PageTableBuilder *b, VOID *base, UINTN pages) {
  b->next = (UINT8 *)base;
  b->end = b->next + pages * PAGE_SIZE;
  b->pml4 = (UINT64 *)b->next;
  ZeroMem(b->next, PAGE_SIZE);
  b->next += PAGE_SIZE;
}

static UINT64 *NextLevel(struct PageTableBuilder *b, UINT64 *table,
                         UINTN index) {
  if (!(table[index] & PTE_PRESENT)) {
    if (b->next + PAGE_SIZE > b->end) {
      return NULL;
    }
    ZeroMem(b->next, PAGE_SIZE);
    table[index] = (UINT64)b->next | PTE_PRESENT | PTE_WRITABLE;
    b->next += PAGE_SIZE;
  }
  return (UINT64 *)(table[index] & PTE_ADDR_MASK);
}

BOOLEAN MapHuge(struct PageTableBuilder *b, UINT64 virt, UINT64 phys) {
  UINT64 *pdpt = NextLevel(b, b->pml4, (virt >> 39) & 0x1ff);
  if (pdpt == NULL) {
    return FALSE;
  }
  UINT64 *pd = NextLevel(b, pdpt, (virt >> 30) & 0x1ff);
  if (pd == NULL) {
    return FALSE;
  }
  pd[(virt >> 21) & 0x1ff] = phys | PTE_PRESENT | PTE_WRITABLE | PTE_HUGE;
  return TRUE;
}

BOOLEAN MapRamRanges(struct PageTableBuilder *b, const struct MemoryMap *map,
                     UINT64 virt_offset) {
  for (UINT64 off = 0; off < map->map_size; off += map->descriptor_size) {
    const EFI_MEMORY_DESCRIPTOR *desc =
        (const EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map->buffer + off);
    if (!IsRamType(desc->Type)) {
      continue;
    }
    UINT64 start = desc->PhysicalStart & ~(HUGE_PAGE_SIZE - 1);
    UINT64 end = (desc->PhysicalStart + desc->NumberOfPages * PAGE_SIZE +
                  HUGE_PAGE_SIZE - 1) &
                 ~(HUGE_PAGE_SIZE - 1);
    for (UINT64 phys = start; phys < end; phys += HUGE_PAGE_SIZE) {
      if (!MapHuge(b, virt_offset + phys, phys)) {
        return FALSE;
      }
    }
  }
  return TRUE;
}
