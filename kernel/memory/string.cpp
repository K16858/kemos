#include <cstddef>

extern "C" {

void* memset(void* dst, int c, size_t n) {
  void* ret = dst;
  __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(c) : "memory");
  return ret;
}

void* memcpy(void* dst, const void* src, size_t n) {
  void* ret = dst;
  __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n)::"memory");
  return ret;
}

void* memmove(void* dst, const void* src, size_t n) {
  if (dst <= src) {
    return memcpy(dst, src, n);
  }
  unsigned char* d = static_cast<unsigned char*>(dst) + n - 1;
  const unsigned char* s = static_cast<const unsigned char*>(src) + n - 1;
  __asm__ volatile("std; rep movsb; cld"
                   : "+D"(d), "+S"(s), "+c"(n)
                   :
                   : "memory");
  return dst;
}

}
