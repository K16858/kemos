#include "memory/heap.hpp"

#include <cstdint>

#include "memory/frame.hpp"
#include "memory/memory.hpp"

namespace {

struct Block {
  size_t size;
  Block* next;
};

constexpr size_t kMinPayload = 16;

Block* g_free_list = nullptr;
uintptr_t g_cur = 0;
uintptr_t g_end = 0;
size_t g_used_bytes = 0;

size_t AlignUp16(size_t n) {
  return (n + 15) & ~static_cast<size_t>(15);
}

void PushFree(Block* b) {
  b->next = g_free_list;
  g_free_list = b;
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
    *link = b->next;
    if (b->size >= size + sizeof(Block) + kMinPayload) {
      Block* rest = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b + 1) + size);
      rest->size = b->size - size - sizeof(Block);
      PushFree(rest);
      b->size = size;
    }
    return b;
  }
  return nullptr;
}

Block* AllocContiguous(size_t total) {
  const size_t pages = (total + kPageSize - 1) / kPageSize;
  uint8_t* first = static_cast<uint8_t*>(AllocPage());
  if (first == nullptr) {
    return nullptr;
  }
  for (size_t i = 1; i < pages; ++i) {
    void* page = AllocPage();
    if (page != first + i * kPageSize) {
      FreePage(page);
      for (size_t j = 0; j < i; ++j) {
        FreePage(first + j * kPageSize);
      }
      return nullptr;
    }
  }
  Block* b = reinterpret_cast<Block*>(first);
  b->size = pages * kPageSize - sizeof(Block);
  return b;
}

}  // namespace

void* KMalloc(size_t size) {
  size = AlignUp16(size == 0 ? 1 : size);

  if (Block* b = TakeFromFreeList(size)) {
    return TakeUsed(b);
  }

  const size_t total = size + sizeof(Block);
  if (total > kPageSize) {
    Block* b = AllocContiguous(total);
    return b == nullptr ? nullptr : TakeUsed(b);
  }

  if (g_cur + total > g_end) {
    void* page = AllocPage();
    if (page == nullptr) {
      return nullptr;
    }
    if (g_end - g_cur >= sizeof(Block) + kMinPayload) {
      Block* rest = reinterpret_cast<Block*>(g_cur);
      rest->size = g_end - g_cur - sizeof(Block);
      PushFree(rest);
    }
    g_cur = reinterpret_cast<uintptr_t>(page);
    g_end = g_cur + kPageSize;
  }
  Block* b = reinterpret_cast<Block*>(g_cur);
  b->size = size;
  g_cur += total;
  return TakeUsed(b);
}

void KFree(void* p) {
  if (p == nullptr) {
    return;
  }
  Block* b = static_cast<Block*>(p) - 1;
  g_used_bytes -= b->size;
  PushFree(b);
}

HeapStats GetHeapStats() {
  HeapStats stats = {g_used_bytes, 0, 0};
  for (Block* b = g_free_list; b != nullptr; b = b->next) {
    stats.free_bytes += b->size;
    ++stats.free_blocks;
  }
  return stats;
}
