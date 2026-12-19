#include <cstddef>

#include "memory/heap.hpp"

void* operator new(size_t size) { return KMalloc(size); }
void* operator new[](size_t size) { return KMalloc(size); }
void operator delete(void* p) noexcept { KFree(p); }
void operator delete[](void* p) noexcept { KFree(p); }
void operator delete(void* p, size_t) noexcept { KFree(p); }
void operator delete[](void* p, size_t) noexcept { KFree(p); }
