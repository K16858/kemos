#include <cstddef>

#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "shell/command.hpp"

namespace {

Status MemmapSummary(Output& out) {
  MemoryMapSummary summary;
  if (!SummarizeMemoryMap(&summary)) {
    return Failure("no memory map");
  }

  out.Size("total_ram", summary.total_ram);
  out.Size("usable", summary.usable);
  out.Size("reserved", summary.reserved);
  out.Size("acpi", summary.acpi);
  out.Size("runtime", summary.runtime);
  out.Uint("descriptors", summary.descriptors);
  return Ok();
}

Status MemmapAll(Output& out) {
  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->buffer == nullptr || map->descriptor_size == 0) {
    return Failure("no memory map");
  }

  out.BeginArray("descriptors");
  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  unsigned i = 0;
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size, ++i) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    out.BeginObject();
    out.Uint("index", i);
    out.Str("type", MemoryTypeName(desc->type));
    out.Hex("physical_start", desc->physical_start);
    out.Uint("pages", desc->number_of_pages);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdMemmap(const char* args, Output& out) {
  if (args[0] == '\0') {
    return MemmapSummary(out);
  }
  if (StrEq(args, "-a")) {
    return MemmapAll(out);
  }
  return UsageError();
}

Status CmdPages(const char* /*args*/, Output& out) {
  const unsigned long long free_pages = FrameFreePages();
  out.Uint("free_pages", free_pages);
  out.Size("free_bytes", free_pages * kPageSize);
  out.Uint("used_pages", FrameUsedPages());
  return Ok();
}

Status CmdAlloc(const char* /*args*/, Output& out) {
  const unsigned long long addr = AllocPage();
  if (addr == 0) {
    return Failure("alloc failed");
  }
  out.Hex("addr", addr);
  return Ok();
}

bool ParseHex(const char* s, unsigned long long* out) {
  if (s == nullptr || *s == '\0' || out == nullptr) {
    return false;
  }
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
  }
  if (*s == '\0') {
    return false;
  }
  unsigned long long value = 0;
  bool found = false;
  while (*s != '\0' && *s != ' ') {
    unsigned digit = 0;
    if (*s >= '0' && *s <= '9') {
      digit = static_cast<unsigned>(*s - '0');
    } else if (*s >= 'a' && *s <= 'f') {
      digit = static_cast<unsigned>(*s - 'a' + 10);
    } else if (*s >= 'A' && *s <= 'F') {
      digit = static_cast<unsigned>(*s - 'A' + 10);
    } else {
      return false;
    }
    value = (value << 4) | digit;
    found = true;
    ++s;
  }
  while (*s == ' ') {
    ++s;
  }
  if (!found || *s != '\0') {
    return false;
  }
  *out = value;
  return true;
}

Status CmdFree(const char* args, Output& out) {
  unsigned long long addr = 0;
  if (!ParseHex(args, &addr)) {
    return UsageError();
  }
  switch (FreePage(addr)) {
    case FreeResult::kOk:
      out.Hex("addr", addr);
      return Ok();
    case FreeResult::kMisaligned:
      return Failure("free failed: misaligned address");
    case FreeResult::kNotManaged:
      return Failure("free failed: not an allocated page");
    case FreeResult::kDoubleFree:
      return Failure("free failed: double free");
  }
  return Ok();
}

Status CmdPaging(const char* /*args*/, Output& out) {
  out.Hex("cr3", PagingCR3());
  out.Hex("hhdm_base", kPhysMapBase);
  out.Hex("map_end", PagingMapEnd());
  out.Hex("kernel_base", kKernelBase);
  out.Hex("kernel_first", KernelFirstAddr());
  out.Hex("kernel_last", KernelLastAddr());
  return Ok();
}

Status MapTest(Output& out) {
  constexpr unsigned long long kTestVirt = 0xffffc00000000000ull;
  const unsigned long long phys = AllocPage();
  if (phys == 0) {
    return Failure("map test: alloc failed");
  }
  if (!MapPage(kTestVirt, phys, kPageWritable)) {
    FreePage(phys);
    return Failure("map test: map failed");
  }
  volatile unsigned* virt = reinterpret_cast<volatile unsigned*>(kTestVirt);
  volatile unsigned* direct = static_cast<volatile unsigned*>(PhysToVirt(phys));
  *virt = 0xdeadbeef;
  uint64_t translated = 0;
  const bool mapped = Translate(kTestVirt, &translated);
  const bool match = *direct == 0xdeadbeef && mapped && translated == phys;
  UnmapPage(kTestVirt);
  const bool gone = !Translate(kTestVirt, &translated);
  FreePage(phys);
  out.Hex("virt", kTestVirt);
  out.Hex("phys", phys);
  out.Bool("passed", match && gone);
  return Ok();
}

Status CmdMap(const char* args, Output& out) {
  if (StrEq(args, "test")) {
    return MapTest(out);
  }
  unsigned long long virt = 0;
  if (!ParseHex(args, &virt)) {
    return UsageError();
  }
  uint64_t phys = 0;
  const bool mapped = Translate(virt, &phys);
  if (mapped) {
  } else {
  }
  out.Hex("virt", virt);
  out.Bool("mapped", mapped);
  if (mapped) {
    out.Hex("phys", phys);
  }
  return Ok();
}

void HeapStatsLine(Output& out, const char* key) {
  const HeapStats stats = GetHeapStats();
  out.BeginObject(key);
  out.Size("used", stats.used_bytes);
  out.Size("free", stats.free_bytes);
  out.Uint("blocks", stats.free_blocks);
  out.Uint("frames", FrameFreePages());
  out.EndObject();
}

void HeapPtrsLine(Output& out, const char* label, const char* name_a, void* a,
                  const char* name_b, void* b) {
  out.BeginObject(label);
  out.Hex(name_a, reinterpret_cast<unsigned long long>(a));
  out.Hex(name_b, reinterpret_cast<unsigned long long>(b));
  out.EndObject();
}

Status CmdHeap(const char* /*args*/, Output& out) {
  HeapStatsLine(out, "initial");
  void* a = KMalloc(100);
  void* b = KMalloc(5000);
  HeapPtrsLine(out, "alloc", "a", a, "b", b);
  HeapStatsLine(out, "after_alloc");
  KFree(a);
  KFree(b);
  HeapStatsLine(out, "after_free");
  void* c = KMalloc(100);
  void* d = KMalloc(5000);
  HeapPtrsLine(out, "realloc", "c", c, "d", d);
  KFree(c);
  KFree(d);
  HeapStatsLine(out, "final");
  return Ok();
}

const Command kCommands[] = {
    {"heap", "run a kernel heap alloc/free self-test", "heap", CmdHeap},
    {"memmap", "show the UEFI memory map (-a: all descriptors)",
     "memmap [-a]", CmdMemmap},
    {"pages", "show physical frame usage", "pages", CmdPages},
    {"alloc", "allocate one physical page", "alloc", CmdAlloc},
    {"free", "free a physical page", "free <addr>", CmdFree},
    {"paging", "show page table info", "paging", CmdPaging},
    {"map", "run the map self-test or translate an address",
     "map test|<virt-hex>", CmdMap},
};

}  // namespace

const CommandTable kMemCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
