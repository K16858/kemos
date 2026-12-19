#pragma once

#include <cstddef>

struct HeapStats {
  size_t used_bytes;
  size_t free_bytes;
  size_t free_blocks;
};

void* KMalloc(size_t size);
void KFree(void* p);
HeapStats GetHeapStats();
