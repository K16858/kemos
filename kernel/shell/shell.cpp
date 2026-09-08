#include "shell/shell.hpp"

#include <cstddef>

#include "shell/printk.hpp"
#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "memory/memory.hpp"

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
  printk("commands: help clear echo uptime sleep memmap\n");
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

void CmdMemmap(const char* /*args*/) {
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
    {"uptime", CmdUptime},
    {"sleep", CmdSleep},
    {"memmap", CmdMemmap},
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
