#include "memory/heap.hpp"

#include <cstdint>

#include "cpu/interrupt_guard.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"

namespace {

struct Block {
  size_t size;
  Block* next;
};

constexpr size_t kMinPayload = 16;

Block* g_free_list = nullptr;
size_t g_used_bytes = 0;

size_t AlignUp16(size_t n) {
  return (n + 15) & ~static_cast<size_t>(15);
}

uint8_t* End(Block* b) {
  return reinterpret_cast<uint8_t*>(b + 1) + b->size;
}

Block* InsertFree(Block* b) {
  Block* prev = nullptr;
  Block** link = &g_free_list;
  while (*link != nullptr && *link < b) {
    prev = *link;
    link = &prev->next;
  }
  b->next = *link;
  *link = b;
  if (b->next != nullptr && End(b) == reinterpret_cast<uint8_t*>(b->next)) {
    b->size += sizeof(Block) + b->next->size;
    b->next = b->next->next;
  }
  if (prev != nullptr && End(prev) == reinterpret_cast<uint8_t*>(b)) {
    prev->size += sizeof(Block) + b->size;
    prev->next = b->next;
    return prev;
  }
  return b;
}

void* TakeUsed(Block* b) {
  g_used_bytes += b->size;
  return b + 1;
}

Block* TakeFromFreeList(size_t size) {
  for (Block** link = &g_free_list; *link != nullptr; link = &(*link)->next) {
    Block* b = *link;
    if (b->size < size) {
      continue;
    }
    if (b->size >= size + sizeof(Block) + kMinPayload) {
      Block* rest = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b + 1) + size);
      rest->size = b->size - size - sizeof(Block);
      rest->next = b->next;
      *link = rest;
      b->size = size;
    } else {
      *link = b->next;
    }
    return b;
  }
  return nullptr;
}

Block* AllocContiguous(size_t total) {
  const size_t pages = (total + kPageSize - 1) / kPageSize;
  const unsigned long long first = AllocPage();
  if (first == 0) {
    return nullptr;
  }
  for (size_t i = 1; i < pages; ++i) {
    const unsigned long long page = AllocPage();
    if (page != first + i * kPageSize) {
      if (page != 0) {
        FreePage(page);
      }
      for (size_t j = 0; j < i; ++j) {
        FreePage(first + j * kPageSize);
      }
      return nullptr;
    }
  }
  Block* b = static_cast<Block*>(PhysToVirt(first));
  b->size = pages * kPageSize - sizeof(Block);
  return b;
}

void ReleasePages(Block* b) {
  const uintptr_t start = reinterpret_cast<uintptr_t>(b);
  const uintptr_t end = reinterpret_cast<uintptr_t>(End(b));
  constexpr uintptr_t kMinRest = sizeof(Block) + kMinPayload;
  uintptr_t lo = (start + kPageSize - 1) & ~(kPageSize - 1);
  uintptr_t hi = end & ~(kPageSize - 1);
  if (lo != start && lo - start < kMinRest) {
    lo += kPageSize;
  }
  if (hi != end && end - hi < kMinRest) {
    hi -= kPageSize;
  }
  if (hi <= lo) {
    return;
  }

  for (Block** link = &g_free_list; *link != nullptr; link = &(*link)->next) {
    if (*link == b) {
      *link = b->next;
      break;
    }
  }
  if (lo != start) {
    b->size = lo - start - sizeof(Block);
    InsertFree(b);
  }
  if (hi != end) {
    Block* tail = reinterpret_cast<Block*>(hi);
    tail->size = end - hi - sizeof(Block);
    InsertFree(tail);
  }
  for (uintptr_t page = lo; page < hi; page += kPageSize) {
    FreePage(VirtToPhys(reinterpret_cast<void*>(page)));
  }
}

}  // namespace

void* KMalloc(size_t size) {
  InterruptGuard guard;
  size = AlignUp16(size == 0 ? 1 : size);

  Block* b = TakeFromFreeList(size);
  if (b == nullptr) {
    Block* fresh = AllocContiguous(size + sizeof(Block));
    if (fresh == nullptr) {
      return nullptr;
    }
    InsertFree(fresh);
    b = TakeFromFreeList(size);
  }
  return TakeUsed(b);
}

void KFree(void* p) {
  if (p == nullptr) {
    return;
  }
  InterruptGuard guard;
  Block* b = static_cast<Block*>(p) - 1;
  g_used_bytes -= b->size;
  ReleasePages(InsertFree(b));
}

HeapStats GetHeapStats() {
  InterruptGuard guard;
  HeapStats stats = {g_used_bytes, 0, 0};
  for (Block* b = g_free_list; b != nullptr; b = b->next) {
    stats.free_bytes += b->size;
    ++stats.free_blocks;
  }
  return stats;
}
