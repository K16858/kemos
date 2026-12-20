#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ulib.h"

// ブロックは隣り合って並ぶ。sizeはヘッダ込みの総サイズ(16の倍数)で、下位bitが使用中の印。
// ヒープの末尾には大きさ0の使用中ブロック(番兵)を置く。空きブロックは大きさ別のリストに並ぶ
struct Block {
  size_t size;
  size_t prev_size;
};

struct FreeBlock {
  struct Block header;
  struct FreeBlock* next;
  struct FreeBlock* prev;
};

#define HEADER sizeof(struct Block)
#define MIN_BLOCK 32
#define GROW_UNIT (64 * 1024)
#define USED 1
#define SMALL_MAX 512
#define SMALL_BINS ((SMALL_MAX - MIN_BLOCK) / 16 + 1)
#define BIN_COUNT 64
#define SCAN_LIMIT 16

static char* heap_end;
static struct FreeBlock* bins[BIN_COUNT];
static uint64_t bin_bits;

static size_t Size(const struct Block* b) { return b->size & ~(size_t)USED; }
static int IsFree(const struct Block* b) { return (b->size & USED) == 0; }

static struct Block* Next(struct Block* b) {
  return (struct Block*)((char*)b + Size(b));
}

// 512以下は16刻みの専用リスト、それより大きいものは2のべきの範囲ごとのリスト
static unsigned BinIndex(size_t size) {
  if (size <= SMALL_MAX) {
    return (unsigned)((size - MIN_BLOCK) / 16);
  }
  const unsigned index = SMALL_BINS + (63 - (unsigned)__builtin_clzll(size)) - 9;
  return index < BIN_COUNT ? index : BIN_COUNT - 1;
}

static void BinInsert(struct FreeBlock* f) {
  const unsigned index = BinIndex(Size(&f->header));
  f->prev = NULL;
  f->next = bins[index];
  if (f->next != NULL) {
    f->next->prev = f;
  }
  bins[index] = f;
  bin_bits |= (uint64_t)1 << index;
}

static void BinRemove(struct FreeBlock* f) {
  if (f->prev != NULL) {
    f->prev->next = f->next;
  } else {
    const unsigned index = BinIndex(Size(&f->header));
    bins[index] = f->next;
    if (f->next == NULL) {
      bin_bits &= ~((uint64_t)1 << index);
    }
  }
  if (f->next != NULL) {
    f->next->prev = f->prev;
  }
}

// [b, b+size)を空きにし、隣の空きブロックと一つにまとめてリストへ入れる
static void Release(struct Block* b, size_t size) {
  struct Block* next = (struct Block*)((char*)b + size);
  if (IsFree(next)) {
    BinRemove((struct FreeBlock*)next);
    size += Size(next);
  }
  if (b->prev_size != 0) {
    struct Block* prev = (struct Block*)((char*)b - b->prev_size);
    if (IsFree(prev)) {
      BinRemove((struct FreeBlock*)prev);
      size += Size(prev);
      b = prev;
    }
  }
  b->size = size;
  ((struct Block*)((char*)b + size))->prev_size = size;
  BinInsert((struct FreeBlock*)b);
}

// 使用中にしたb(総サイズtotal)の先頭needバイトを残し、余りを空きに戻す
static void Shrink(struct Block* b, size_t total, size_t need) {
  if (total - need >= MIN_BLOCK) {
    b->size = need | USED;
    struct Block* rest = (struct Block*)((char*)b + need);
    rest->prev_size = need;
    Release(rest, total - need);
  } else {
    b->size = total | USED;
    Next(b)->prev_size = total;
  }
}

static int Extend(size_t need) {
  const int first = heap_end == NULL;
  char* old_end = first ? (char*)syscall3(SYS_BRK, 0, 0, 0) + HEADER : heap_end;
  const size_t grow = (need + GROW_UNIT - 1) & ~(size_t)(GROW_UNIT - 1);
  if (syscall3(SYS_BRK, (long)(old_end + grow), 0, 0) < 0) {
    return 0;
  }
  struct Block* b = (struct Block*)(old_end - HEADER);
  if (first) {
    b->size = USED;
    b->prev_size = 0;
  }
  heap_end = old_end + grow;
  struct Block* sentinel = (struct Block*)(heap_end - HEADER);
  sentinel->size = USED;
  Release(b, grow);
  return 1;
}

static size_t Need(size_t n) {
  size_t need = (n + HEADER + 15) & ~(size_t)15;
  return need < MIN_BLOCK ? MIN_BLOCK : need;
}

static struct FreeBlock* Find(size_t need) {
  unsigned index = BinIndex(need);
  if (need > SMALL_MAX) {
    int scanned = 0;
    for (struct FreeBlock* f = bins[index]; f != NULL && scanned < SCAN_LIMIT;
         f = f->next, ++scanned) {
      if (Size(&f->header) >= need) {
        return f;
      }
    }
    ++index;
  }
  const uint64_t bits =
      index < BIN_COUNT ? bin_bits & (~(uint64_t)0 << index) : 0;
  return bits != 0 ? bins[__builtin_ctzll(bits)] : NULL;
}

void* malloc(size_t n) {
  if (n > (size_t)1 << 40) {
    errno = ENOMEM;
    return NULL;
  }
  const size_t need = Need(n);
  struct FreeBlock* f = Find(need);
  if (f == NULL) {
    if (!Extend(need) || (f = Find(need)) == NULL) {
      errno = ENOMEM;
      return NULL;
    }
  }
  struct Block* b = &f->header;
  const size_t total = Size(b);
  BinRemove(f);
  Shrink(b, total, need);
  return (char*)b + HEADER;
}

void free(void* p) {
  if (p == NULL) {
    return;
  }
  struct Block* b = (struct Block*)((char*)p - HEADER);
  Release(b, Size(b));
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
  size_t total = Size(b);
  if (total < need) {
    struct Block* next = Next(b);
    if (!IsFree(next) || total + Size(next) < need) {
      void* copy = malloc(n);
      if (copy == NULL) {
        return NULL;
      }
      memcpy(copy, p, total - HEADER);
      free(p);
      return copy;
    }
    BinRemove((struct FreeBlock*)next);
    total += Size(next);
  }
  Shrink(b, total, need);
  return p;
}
