#include "memory/heap.hpp"

#include <cstdint>

#include "memory/frame.hpp"
#include "memory/memory.hpp"

namespace {

uintptr_t g_cur = 0;
uintptr_t g_end = 0;

size_t AlignUp16(size_t n) {
  return (n + 15) & ~static_cast<size_t>(15);
}

}  // namespace

void* KMalloc(size_t size) {
  size = AlignUp16(size == 0 ? 1 : size);

  if (size > kPageSize) {
    const size_t pages = (size + kPageSize - 1) / kPageSize;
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
    return first;
  }

  if (g_cur + size > g_end) {
    void* page = AllocPage();
    if (page == nullptr) {
      return nullptr;
    }
    g_cur = reinterpret_cast<uintptr_t>(page);
    g_end = g_cur + kPageSize;
  }
  void* p = reinterpret_cast<void*>(g_cur);
  g_cur += size;
  return p;
}
