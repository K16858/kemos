#pragma once

#include <Uefi.h>

#include "MemoryMap.h"

#define PAGE_SIZE 0x1000ull
#define HUGE_PAGE_SIZE 0x200000ull

struct PageTableBuilder {
  UINT64 *pml4;
  UINT8 *next;
  UINT8 *end;
};

UINTN CountPageTablePages(UINT64 ram_end);
UINT64 CalcRamEnd(const struct MemoryMap *map);
void InitPageTableBuilder(struct PageTableBuilder *b, VOID *base, UINTN pages);
BOOLEAN MapHuge(struct PageTableBuilder *b, UINT64 virt, UINT64 phys);
BOOLEAN MapRamRanges(struct PageTableBuilder *b, const struct MemoryMap *map,
                     UINT64 virt_offset);
