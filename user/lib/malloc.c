#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ulib.h"

// ブロックは隣り合って並ぶ。sizeはヘッダ込みの総サイズ(16の倍数)で、下位bitが使用中の印
struct Block {
  size_t size;
  size_t prev_size;
};

#define HEADER sizeof(struct Block)
#define MIN_BLOCK 32
#define GROW_UNIT (64 * 1024)
#define USED 1

static char* heap_start;
static char* heap_end;

static size_t Size(const struct Block* b) { return b->size & ~(size_t)USED; }
static int IsFree(const struct Block* b) { return (b->size & USED) == 0; }

static struct Block* Next(struct Block* b) {
  struct Block* next = (struct Block*)((char*)b + Size(b));
  return (char*)next < heap_end ? next : NULL;
}

static struct Block* Prev(struct Block* b) {
  return b->prev_size != 0 ? (struct Block*)((char*)b - b->prev_size) : NULL;
}

static void SetNextPrevSize(struct Block* b) {
  struct Block* next = Next(b);
  if (next != NULL) {
    next->prev_size = Size(b);
  }
}

static int Extend(size_t need) {
  if (heap_start == NULL) {
    heap_start = heap_end = (char*)syscall3(SYS_BRK, 0, 0, 0);
  }
  const size_t grow = (need + GROW_UNIT - 1) & ~(size_t)(GROW_UNIT - 1);
  if (syscall3(SYS_BRK, (long)(heap_end + grow), 0, 0) < 0) {
    return 0;
  }
  struct Block* b = (struct Block*)heap_end;
  heap_end += grow;
  b->size = grow;
  b->prev_size = 0;
  struct Block* last = NULL;
  for (struct Block* it = (struct Block*)heap_start; it != b; it = Next(it)) {
    last = it;
  }
  if (last != NULL && IsFree(last)) {
    last->size += grow;
  } else if (last != NULL) {
    b->prev_size = Size(last);
  }
  return 1;
}

static void Split(struct Block* b, size_t need) {
  const size_t total = Size(b);
  if (total - need >= MIN_BLOCK) {
    b->size = need | USED;
    struct Block* rest = (struct Block*)((char*)b + need);
    rest->size = total - need;
    rest->prev_size = need;
    const struct Block* after = Next(rest);
    if (after != NULL && IsFree(after)) {
      rest->size += Size(after);
    }
    SetNextPrevSize(rest);
  } else {
    b->size = total | USED;
  }
}

static size_t Need(size_t n) {
  size_t need = (n + HEADER + 15) & ~(size_t)15;
  return need < MIN_BLOCK ? MIN_BLOCK : need;
}

void* malloc(size_t n) {
  if (n > (size_t)1 << 40) {
    errno = ENOMEM;
    return NULL;
  }
  const size_t need = Need(n);
  for (int attempt = 0; attempt < 2; ++attempt) {
    for (struct Block* b = (struct Block*)heap_start; b != NULL; b = Next(b)) {
      if (IsFree(b) && Size(b) >= need) {
        Split(b, need);
        return (char*)b + HEADER;
      }
    }
    if (attempt == 0 && !Extend(need)) {
      break;
    }
  }
  errno = ENOMEM;
  return NULL;
}

void free(void* p) {
  if (p == NULL) {
    return;
  }
  struct Block* b = (struct Block*)((char*)p - HEADER);
  b->size &= ~(size_t)USED;
  struct Block* next = Next(b);
  if (next != NULL && IsFree(next)) {
    b->size += Size(next);
  }
  struct Block* prev = Prev(b);
  if (prev != NULL && IsFree(prev)) {
    prev->size += Size(b);
    b = prev;
  }
  SetNextPrevSize(b);
}

void* calloc(size_t count, size_t size) {
  if (size != 0 && count > (size_t)-1 / size) {
    errno = ENOMEM;
    return NULL;
  }
  void* p = malloc(count * size);
  return p != NULL ? memset(p, 0, count * size) : NULL;
}

void* realloc(void* p, size_t n) {
  if (p == NULL) {
    return malloc(n);
  }
  struct Block* b = (struct Block*)((char*)p - HEADER);
  const size_t need = Need(n);
  if (Size(b) < need) {
    struct Block* next = Next(b);
    if (next != NULL && IsFree(next) && Size(b) + Size(next) >= need) {
      b->size = (Size(b) + Size(next)) | USED;
      SetNextPrevSize(b);
    } else {
      void* copy = malloc(n);
      if (copy == NULL) {
        return NULL;
      }
      memcpy(copy, p, Size(b) - HEADER);
      free(p);
      return copy;
    }
  }
  Split(b, need);
  return p;
}
