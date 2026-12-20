#include "memory/frame.hpp"

#include "cpu/interrupt_guard.hpp"
#include "memory/memory.hpp"

namespace {

constexpr unsigned long long kMinAddr = 0x100000;
constexpr int kMaxRanges = 128;
constexpr unsigned long long kBitsPerWord = 64;

struct FrameRange {
  unsigned long long start;
  unsigned long long pages;
};

FrameRange g_ranges[kMaxRanges];
int g_range_count = 0;
unsigned long long* g_managed = nullptr;
unsigned long long* g_free = nullptr;
unsigned long long g_total_pages = 0;
unsigned long long g_managed_pages = 0;
unsigned long long g_free_pages = 0;
unsigned long long g_first_free = 0;
unsigned long long g_boot_first = 0;
unsigned long long g_boot_last = 0;

bool TestBit(const unsigned long long* bitmap, unsigned long long index) {
  return (bitmap[index / kBitsPerWord] >> (index % kBitsPerWord)) & 1;
}

void SetBit(unsigned long long* bitmap, unsigned long long index) {
  bitmap[index / kBitsPerWord] |= 1ull << (index % kBitsPerWord);
}

void ClearBit(unsigned long long* bitmap, unsigned long long index) {
  bitmap[index / kBitsPerWord] &= ~(1ull << (index % kBitsPerWord));
}

void BuildBitmaps() {
  for (int i = 0; i < g_range_count; ++i) {
    const unsigned long long first = g_ranges[i].start / kPageSize;
    for (unsigned long long j = 0; j < g_ranges[i].pages; ++j) {
      const unsigned long long index = first + j;
      SetBit(g_managed, index);
      SetBit(g_free, index);
      ++g_managed_pages;
    }
  }
  g_free_pages = g_managed_pages;
}

unsigned long long AlignUp(unsigned long long value) {
  return (value + kPageSize - 1) & ~(kPageSize - 1);
}

unsigned long long AlignDown(unsigned long long value) {
  return value & ~(kPageSize - 1);
}

void AddRange(unsigned long long start, unsigned long long end) {
  start = AlignUp(start);
  end = AlignDown(end);
  if (end <= start || g_range_count >= kMaxRanges) {
    return;
  }
  g_ranges[g_range_count].start = start;
  g_ranges[g_range_count].pages = (end - start) / kPageSize;
  ++g_range_count;
}

void AddExcluding(unsigned long long start, unsigned long long end,
                  unsigned long long hole_start, unsigned long long hole_end) {
  if (end <= start) {
    return;
  }
  if (hole_end <= start || end <= hole_start) {
    AddRange(start, end);
    return;
  }
  if (start < hole_start) {
    AddRange(start, hole_start);
  }
  if (hole_end < end) {
    AddRange(hole_end, end);
  }
}

void AddUsable(unsigned long long start, unsigned long long end,
               unsigned long long kernel_start, unsigned long long kernel_end,
               unsigned long long fb_start, unsigned long long fb_end) {
  if (start < kMinAddr) {
    start = kMinAddr;
  }
  if (end <= start) {
    return;
  }
  if (kernel_end <= start || end <= kernel_start) {
    AddExcluding(start, end, fb_start, fb_end);
    return;
  }
  if (start < kernel_start) {
    AddExcluding(start, kernel_start, fb_start, fb_end);
  }
  if (kernel_end < end) {
    AddExcluding(kernel_end, end, fb_start, fb_end);
  }
}

void CarveHole(unsigned long long hole_start, unsigned long long hole_end) {
  hole_start = AlignDown(hole_start);
  hole_end = AlignUp(hole_end);
  if (hole_end <= hole_start) {
    return;
  }

  FrameRange out[kMaxRanges];
  int out_count = 0;
  for (int i = 0; i < g_range_count; ++i) {
    const unsigned long long start = g_ranges[i].start;
    const unsigned long long end = start + g_ranges[i].pages * kPageSize;
    if (hole_end <= start || end <= hole_start) {
      if (out_count < kMaxRanges) {
        out[out_count++] = g_ranges[i];
      }
      continue;
    }
    if (start < hole_start && out_count < kMaxRanges) {
      out[out_count].start = start;
      out[out_count].pages = (hole_start - start) / kPageSize;
      if (out[out_count].pages > 0) {
        ++out_count;
      }
    }
    if (hole_end < end && out_count < kMaxRanges) {
      out[out_count].start = hole_end;
      out[out_count].pages = (end - hole_end) / kPageSize;
      if (out[out_count].pages > 0) {
        ++out_count;
      }
    }
  }
  g_range_count = out_count;
  for (int i = 0; i < out_count; ++i) {
    g_ranges[i] = out[i];
  }
}

bool PlaceBitmaps() {
  unsigned long long max_end = 0;
  for (int i = 0; i < g_range_count; ++i) {
    const unsigned long long end =
        g_ranges[i].start + g_ranges[i].pages * kPageSize;
    if (end > max_end) {
      max_end = end;
    }
  }
  g_total_pages = max_end / kPageSize;
  const unsigned long long words =
      (g_total_pages + kBitsPerWord - 1) / kBitsPerWord;
  const unsigned long long bytes = 2 * words * sizeof(unsigned long long);
  const unsigned long long pages = AlignUp(bytes) / kPageSize;

  for (int i = 0; i < g_range_count; ++i) {
    if (g_ranges[i].pages < pages) {
      continue;
    }
    const unsigned long long base = g_ranges[i].start;
    if (base < g_boot_last && g_boot_first < base + pages * kPageSize) {
      continue;
    }
    g_managed = static_cast<unsigned long long*>(PhysToVirt(base));
    g_free = g_managed + words;
    for (unsigned long long j = 0; j < 2 * words; ++j) {
      g_managed[j] = 0;
    }
    CarveHole(base, base + pages * kPageSize);
    return true;
  }
  return false;
}

}  // namespace

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last,
                              unsigned long long boot_first,
                              unsigned long long boot_last) {
  g_range_count = 0;
  g_managed = nullptr;
  g_free = nullptr;
  g_total_pages = 0;
  g_managed_pages = 0;
  g_free_pages = 0;
  g_first_free = 0;
  g_boot_first = AlignDown(boot_first);
  g_boot_last = AlignUp(boot_last);

  const unsigned long long kernel_start = AlignDown(kernel_first);
  const unsigned long long kernel_end = AlignUp(kernel_last);
  const unsigned long long fb_start =
      reinterpret_cast<unsigned long long>(frame_buffer_config.frame_buffer);
  const unsigned long long fb_end =
      fb_start +
      static_cast<unsigned long long>(frame_buffer_config.pixels_per_scan_line) *
          frame_buffer_config.vertical_resolution * 4;

  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->buffer == nullptr || map->descriptor_size == 0) {
    return;
  }

  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    if (!IsUsableMemoryType(desc->type)) {
      continue;
    }
    const unsigned long long start = desc->physical_start;
    const unsigned long long end =
        start + desc->number_of_pages * kPageSize;
    AddUsable(start, end, kernel_start, kernel_end, AlignDown(fb_start),
              AlignUp(fb_end));
  }

  if (!PlaceBitmaps()) {
    g_range_count = 0;
    return;
  }
  BuildBitmaps();
  for (unsigned long long addr = g_boot_first; addr < g_boot_last;
       addr += kPageSize) {
    const unsigned long long index = addr / kPageSize;
    if (index < g_total_pages && TestBit(g_managed, index) &&
        TestBit(g_free, index)) {
      ClearBit(g_free, index);
      --g_free_pages;
    }
  }
}

void ReleaseBootMemory(unsigned long long keep_first) {
  for (unsigned long long addr = g_boot_first; addr < keep_first;
       addr += kPageSize) {
    FreePage(addr);
  }
}

unsigned long long FrameFreePages() {
  return g_free_pages;
}

unsigned long long FrameUsedPages() {
  return g_managed_pages - g_free_pages;
}

unsigned long long AllocPage() {
  InterruptGuard guard;
  for (unsigned long long i = g_first_free; i < g_total_pages; ++i) {
    if (TestBit(g_free, i)) {
      ClearBit(g_free, i);
      --g_free_pages;
      g_first_free = i + 1;
      return i * kPageSize;
    }
  }
  g_first_free = g_total_pages;
  return 0;
}

unsigned long long AllocPages(unsigned long long count) {
  InterruptGuard guard;
  unsigned long long run = 0;
  for (unsigned long long i = g_first_free; i < g_total_pages; ++i) {
    run = TestBit(g_free, i) ? run + 1 : 0;
    if (run == count) {
      const unsigned long long first = i + 1 - count;
      for (unsigned long long j = first; j <= i; ++j) {
        ClearBit(g_free, j);
      }
      g_free_pages -= count;
      return first * kPageSize;
    }
  }
  return 0;
}

FreeResult FreePage(unsigned long long addr) {
  InterruptGuard guard;
  if ((addr & (kPageSize - 1)) != 0) {
    return FreeResult::kMisaligned;
  }
  const unsigned long long index = addr / kPageSize;
  if (index >= g_total_pages || !TestBit(g_managed, index)) {
    return FreeResult::kNotManaged;
  }
  if (TestBit(g_free, index)) {
    return FreeResult::kDoubleFree;
  }
  SetBit(g_free, index);
  ++g_free_pages;
  if (index < g_first_free) {
    g_first_free = index;
  }
  return FreeResult::kOk;
}
