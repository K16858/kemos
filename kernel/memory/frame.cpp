#include "memory/frame.hpp"

#include "memory/memory.hpp"

namespace {

constexpr unsigned long long kMinAddr = 0x100000;
constexpr int kMaxRanges = 128;
constexpr int kMaxFreeStack = 1024;

struct FrameRange {
  unsigned long long start;
  unsigned long long pages;
};

FrameRange g_ranges[kMaxRanges];
int g_range_count = 0;
void* g_free_stack[kMaxFreeStack];
int g_free_count = 0;
unsigned long long g_used_pages = 0;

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

}  // namespace

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last) {
  g_range_count = 0;
  g_free_count = 0;
  g_used_pages = 0;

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

  unsigned long long rsp = 0;
  __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
  constexpr unsigned long long kStackGuard = 1024ull * 1024;
  const unsigned long long stack_start =
      (rsp > kStackGuard) ? (rsp - kStackGuard) : 0;
  CarveHole(stack_start, rsp + kPageSize);
}

unsigned long long FrameFreePages() {
  unsigned long long pages = static_cast<unsigned long long>(g_free_count);
  for (int i = 0; i < g_range_count; ++i) {
    pages += g_ranges[i].pages;
  }
  return pages;
}

unsigned long long FrameUsedPages() {
  return g_used_pages;
}

void* AllocPage() {
  if (g_free_count > 0) {
    ++g_used_pages;
    return g_free_stack[--g_free_count];
  }
  for (int i = g_range_count - 1; i >= 0; --i) {
    if (g_ranges[i].pages == 0) {
      continue;
    }
    --g_ranges[i].pages;
    const unsigned long long addr =
        g_ranges[i].start + g_ranges[i].pages * kPageSize;
    ++g_used_pages;
    return reinterpret_cast<void*>(addr);
  }
  return nullptr;
}

void FreePage(void* page) {
  if (page == nullptr) {
    return;
  }
  const unsigned long long addr = reinterpret_cast<unsigned long long>(page);
  if ((addr & (kPageSize - 1)) != 0 || g_free_count >= kMaxFreeStack) {
    return;
  }
  g_free_stack[g_free_count++] = page;
  --g_used_pages;
}
