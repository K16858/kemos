#include "shell/shell.hpp"

#include <cstddef>

#include "acpi/acpi.hpp"
#include "shell/printk.hpp"
#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"

namespace {

Console* g_console = nullptr;

bool StrEq(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

void SplitLine(const char* line, char* cmd, size_t cmd_max, const char** args) {
  while (*line == ' ') {
    ++line;
  }

  size_t i = 0;
  while (line[i] != '\0' && line[i] != ' ' && i + 1 < cmd_max) {
    cmd[i] = line[i];
    ++i;
  }
  cmd[i] = '\0';

  const char* rest = line + i;
  while (*rest == ' ') {
    ++rest;
  }
  *args = (*rest == '\0') ? "" : rest;
}

void PrintPrompt() {
  printk("> ");
}

void CmdHelp(const char* /*args*/) {
  printk(
      "commands: help clear echo heap uptime sleep memmap pages alloc free paging map fault acpi\n");
}

void CmdClear(const char* /*args*/) {
  if (g_console != nullptr) {
    g_console->Clear();
  }
}

void CmdEcho(const char* args) {
  if (args[0] == '\0') {
    printk("\n");
    return;
  }
  printk("%s\n", args);
}

void CmdUptime(const char* /*args*/) {
  const uint64_t ticks = TimerGetTicks();
  const uint32_t freq = TimerFrequency();
  const unsigned sec = static_cast<unsigned>(ticks / freq);
  const unsigned frac = static_cast<unsigned>((ticks % freq) * 100 / freq);
  printk("uptime: %u.%02u s (%u ticks)\n", sec, frac,
         static_cast<unsigned>(ticks));
}

bool ParseUint(const char* s, unsigned* out) {
  if (s == nullptr || *s == '\0' || out == nullptr) {
    return false;
  }
  unsigned value = 0;
  bool found = false;
  while (*s >= '0' && *s <= '9') {
    value = value * 10 + static_cast<unsigned>(*s - '0');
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

void CmdSleep(const char* args) {
  unsigned sec = 0;
  if (!ParseUint(args, &sec)) {
    printk("usage: sleep <seconds>\n");
    return;
  }
  SleepMs(sec * 1000u);
}

void PrintPaddedLabel(const char* label) {
  printk("%s", label);
  size_t n = 0;
  while (label[n] != '\0') {
    ++n;
  }
  while (n < 16) {
    printk(" ");
    ++n;
  }
}

void PrintBytes(unsigned long long bytes) {
  constexpr unsigned long long kGiB = 1024ull * 1024 * 1024;
  constexpr unsigned long long kMiB = 1024ull * 1024;
  constexpr unsigned long long kKiB = 1024ull;
  if (bytes >= kGiB) {
    const unsigned whole = static_cast<unsigned>(bytes / kGiB);
    const unsigned frac =
        static_cast<unsigned>((bytes % kGiB) * 10 / kGiB);
    printk("%u.%u GiB", whole, frac);
  } else if (bytes >= kMiB) {
    printk("%lu MiB", bytes / kMiB);
  } else if (bytes >= kKiB) {
    printk("%lu KiB", bytes / kKiB);
  } else {
    printk("%lu B", bytes);
  }
}

void PrintMemmapSummary() {
  MemoryMapSummary summary;
  if (!SummarizeMemoryMap(&summary)) {
    printk("no memory map\n");
    return;
  }

  PrintPaddedLabel("Total RAM:");
  PrintBytes(summary.total_ram);
  printk("\n");
  PrintPaddedLabel("Usable:");
  PrintBytes(summary.usable);
  printk("\n");
  PrintPaddedLabel("Reserved:");
  PrintBytes(summary.reserved);
  printk("\n");
  PrintPaddedLabel("ACPI:");
  PrintBytes(summary.acpi);
  printk("\n");
  PrintPaddedLabel("Runtime:");
  PrintBytes(summary.runtime);
  printk("\n");
  PrintPaddedLabel("Descriptors:");
  printk("%u\n", summary.descriptors);
}

void PrintMemmapAll() {
  const MemoryMap* map = GetMemoryMap();
  if (map == nullptr || map->buffer == nullptr || map->descriptor_size == 0) {
    printk("no memory map\n");
    return;
  }

  const uint8_t* p = static_cast<const uint8_t*>(map->buffer);
  unsigned i = 0;
  for (unsigned long long off = 0;
       off + sizeof(MemoryDescriptor) <= map->map_size;
       off += map->descriptor_size, ++i) {
    const MemoryDescriptor* desc =
        reinterpret_cast<const MemoryDescriptor*>(p + off);
    printk("%u %s 0x%lx %lu\n", i, MemoryTypeName(desc->type),
           desc->physical_start, desc->number_of_pages);
  }
}

void CmdMemmap(const char* args) {
  if (args[0] == '\0') {
    PrintMemmapSummary();
    return;
  }
  if (StrEq(args, "-a")) {
    PrintMemmapAll();
    return;
  }
  printk("usage: memmap [-a]\n");
}

void CmdPages(const char* /*args*/) {
  const unsigned long long free_pages = FrameFreePages();
  PrintPaddedLabel("free:");
  printk("%lu pages (", free_pages);
  PrintBytes(free_pages * kPageSize);
  printk(")\n");
  PrintPaddedLabel("used:");
  printk("%lu pages\n", FrameUsedPages());
}

void CmdAlloc(const char* /*args*/) {
  void* page = AllocPage();
  if (page == nullptr) {
    printk("alloc failed\n");
    return;
  }
  printk("0x%lx\n", reinterpret_cast<unsigned long long>(page));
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

void CmdFree(const char* args) {
  unsigned long long addr = 0;
  if (!ParseHex(args, &addr)) {
    printk("usage: free <addr>\n");
    return;
  }
  switch (FreePage(reinterpret_cast<void*>(addr))) {
    case FreeResult::kOk:
      break;
    case FreeResult::kMisaligned:
      printk("free failed: misaligned address\n");
      break;
    case FreeResult::kNotManaged:
      printk("free failed: not an allocated page\n");
      break;
    case FreeResult::kDoubleFree:
      printk("free failed: double free\n");
      break;
  }
}

void CmdPaging(const char* /*args*/) {
  printk("cr3: 0x%lx\n", PagingCR3());
  printk("map: 0x0 - 0x%lx (identity, 4KiB)\n", PagingMapEnd());
}

void MapTest() {
  constexpr unsigned long long kTestVirt = 0xffff900000000000ull;
  void* frame = AllocPage();
  if (frame == nullptr) {
    printk("map test: alloc failed\n");
    return;
  }
  const unsigned long long phys = reinterpret_cast<unsigned long long>(frame);
  if (!MapPage(kTestVirt, phys, kPageWritable)) {
    printk("map test: map failed\n");
    FreePage(frame);
    return;
  }
  volatile unsigned* virt = reinterpret_cast<volatile unsigned*>(kTestVirt);
  volatile unsigned* direct = reinterpret_cast<volatile unsigned*>(phys);
  *virt = 0xdeadbeef;
  uint64_t translated = 0;
  const bool mapped = Translate(kTestVirt, &translated);
  const bool match = *direct == 0xdeadbeef && mapped && translated == phys;
  UnmapPage(kTestVirt);
  const bool gone = !Translate(kTestVirt, &translated);
  FreePage(frame);
  printk("map test: virt=0x%lx phys=0x%lx %s\n", kTestVirt, phys,
         (match && gone) ? "ok" : "FAILED");
}

void CmdMap(const char* args) {
  if (StrEq(args, "test")) {
    MapTest();
    return;
  }
  unsigned long long virt = 0;
  if (!ParseHex(args, &virt)) {
    printk("usage: map test|<virt-hex>\n");
    return;
  }
  uint64_t phys = 0;
  if (Translate(virt, &phys)) {
    printk("0x%lx -> 0x%lx\n", virt, phys);
  } else {
    printk("0x%lx not mapped\n", virt);
  }
}

void PrintHeapStats() {
  const HeapStats stats = GetHeapStats();
  printk("heap used=%lu free=%lu blocks=%lu frames=%lu\n",
         (unsigned long)stats.used_bytes, (unsigned long)stats.free_bytes,
         (unsigned long)stats.free_blocks, (unsigned long)FrameFreePages());
}

void CmdHeap(const char* /*args*/) {
  PrintHeapStats();
  void* a = KMalloc(100);
  void* b = KMalloc(5000);
  printk("alloc a=0x%lx b=0x%lx\n", (unsigned long)a, (unsigned long)b);
  PrintHeapStats();
  KFree(a);
  KFree(b);
  PrintHeapStats();
  void* c = KMalloc(100);
  void* d = KMalloc(5000);
  printk("realloc c=0x%lx d=0x%lx\n", (unsigned long)c, (unsigned long)d);
  KFree(c);
  KFree(d);
  PrintHeapStats();
}

void CmdFault(const char* args) {
  if (StrEq(args, "pf")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0xffff800000000000ull));
  } else if (StrEq(args, "ud")) {
    __asm__ volatile("ud2");
  } else if (StrEq(args, "gp")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0x0000800000000000ull));
  } else if (StrEq(args, "df")) {
    __asm__ volatile("mov %0, %%rsp; int3" : : "r"(0xffff800000000000ull));
  } else {
    printk("usage: fault pf|ud|gp|df\n");
  }
}

void CmdAcpi(const char* /*args*/) {
  const AcpiTableInfo* tables = AcpiTables();
  for (int i = 0; i < AcpiTableCount(); ++i) {
    printk("%s 0x%lx %u\n", tables[i].signature, tables[i].address,
           tables[i].length);
  }

  const MadtInfo& madt = GetMadt();
  if (madt.valid) {
    printk("MADT lapic=0x%lx cpus=%d\n", madt.local_apic_address,
           madt.num_cpus);
    for (int i = 0; i < madt.num_cpus; ++i) {
      printk("  cpu acpi_id=%u apic_id=%u\n", madt.cpus[i].acpi_id,
             madt.cpus[i].apic_id);
    }
    for (int i = 0; i < madt.num_ioapics; ++i) {
      printk("  ioapic id=%u addr=0x%x gsi_base=%u\n", madt.ioapics[i].id,
             madt.ioapics[i].address, madt.ioapics[i].gsi_base);
    }
    for (int i = 0; i < madt.num_overrides; ++i) {
      printk("  override bus=%u irq=%u gsi=%u flags=0x%x\n",
             madt.overrides[i].bus, madt.overrides[i].source,
             madt.overrides[i].gsi, madt.overrides[i].flags);
    }
  }

  const McfgInfo& mcfg = GetMcfg();
  if (mcfg.valid) {
    for (int i = 0; i < mcfg.num_entries; ++i) {
      printk("MCFG base=0x%lx seg=%u bus=%u-%u\n", mcfg.entries[i].base,
             mcfg.entries[i].segment, mcfg.entries[i].start_bus,
             mcfg.entries[i].end_bus);
    }
  }

  const FadtInfo& fadt = GetFadt();
  if (fadt.valid) {
    printk("FADT pm_timer=0x%x len=%u %s century=%u\n", fadt.pm_timer_port,
           fadt.pm_timer_length, fadt.pm_timer_32bit ? "32bit" : "24bit",
           fadt.century_register);
  }
}

using CommandHandler = void (*)(const char* args);

struct Command {
  const char* name;
  CommandHandler handler;
};

const Command commands[] = {
    {"help", CmdHelp},
    {"clear", CmdClear},
    {"clean", CmdClear},
    {"echo", CmdEcho},
    {"heap", CmdHeap},
    {"uptime", CmdUptime},
    {"sleep", CmdSleep},
    {"memmap", CmdMemmap},
    {"pages", CmdPages},
    {"alloc", CmdAlloc},
    {"free", CmdFree},
    {"paging", CmdPaging},
    {"map", CmdMap},
    {"fault", CmdFault},
    {"acpi", CmdAcpi},
};

void Execute(const char* line) {
  char cmd[32];
  const char* args = nullptr;
  SplitLine(line, cmd, sizeof(cmd), &args);

  if (cmd[0] == '\0') {
    return;
  }

  for (const Command& command : commands) {
    if (StrEq(cmd, command.name)) {
      command.handler(args);
      return;
    }
  }
  printk("unknown: %s\n", cmd);
}

}  // namespace

void InitializeShell(Console* console) {
  g_console = console;
  InitializeReadLine(console);
  PrintPrompt();
}

void ShellPoll() {
  char line[128];
  if (!ReadLineTryGetLine(line, sizeof(line))) {
    return;
  }
  Execute(line);
  PrintPrompt();
}
