#include "shell/shell.hpp"

#include <cstddef>

#include "cpu/interrupt_guard.hpp"
#include "drivers/serial.hpp"
#include "input/keyboard.hpp"
#include "input/keyboard_queue.hpp"
#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

Console* g_console = nullptr;

const CommandTable* const kTables[] = {
    &kSysCommands,
    &kMemCommands,
    &kDebugCommands,
    &kAcpiCommands,
    &kApicCommands,
    &kTimeCommands,
    &kPciCommands,
    &kNetCommands,
    &kUsbCommands,
    &kDiskCommands,
    &kTaskCommands,
    &kProcCommands,
    &kFsCommands,
};

char* SplitLine(char* line, char* cmd, size_t cmd_max) {
  while (*line == ' ') {
    ++line;
  }

  size_t i = 0;
  while (line[i] != '\0' && line[i] != ' ' && i + 1 < cmd_max) {
    cmd[i] = line[i];
    ++i;
  }
  cmd[i] = '\0';

  char* rest = line + i;
  while (*rest == ' ') {
    ++rest;
  }
  return rest;
}

bool IsJsonFlag(const char* p) {
  const char* flag = "--json";
  while (*flag != '\0' && *p == *flag) {
    ++p;
    ++flag;
  }
  return *flag == '\0' && (*p == '\0' || *p == ' ');
}

// Removes every "--json" token from args in place; returns whether one existed.
bool ExtractJsonFlag(char* args) {
  bool found = false;
  char* p = args;
  while (*p != '\0') {
    if ((p == args || p[-1] == ' ') && IsJsonFlag(p)) {
      char* src = p + 6;
      while (*src == ' ') {
        ++src;
      }
      char* dst = p;
      while ((*dst++ = *src++) != '\0') {
      }
      found = true;
      continue;
    }
    ++p;
  }
  size_t n = 0;
  while (args[n] != '\0') {
    ++n;
  }
  while (n > 0 && args[n - 1] == ' ') {
    args[--n] = '\0';
  }
  return found;
}

size_t Append(char* buf, size_t size, size_t len, const char* s) {
  while (*s != '\0' && len + 1 < size) {
    buf[len++] = *s++;
  }
  buf[len] = '\0';
  return len;
}

const Command* FindCommand(const char* name) {
  for (const CommandTable* table : kTables) {
    for (size_t i = 0; i < table->count; ++i) {
      if (StrEq(name, table->commands[i].name)) {
        return &table->commands[i];
      }
    }
  }
  return nullptr;
}

WaitQueue g_input_wait;

void PollSerial() {
  char c;
  while (!ReadLineReady() && SerialRxPop(&c)) {
    if (c == '\r') {
      c = '\n';
    } else if (c == 0x7f) {
      c = '\b';
    }
    ReadLinePushChar(c);
  }
}

void PrintPrompt() {
  printk("> ");
}

void Execute(const char* line) {
  char buf[128];
  size_t n = 0;
  while (line[n] != '\0' && n + 1 < sizeof(buf)) {
    buf[n] = line[n];
    ++n;
  }
  buf[n] = '\0';

  char cmd[32];
  char* args = SplitLine(buf, cmd, sizeof(cmd));
  if (cmd[0] == '\0') {
    return;
  }

  Output out(ExtractJsonFlag(args));
  char message[96];

  const Command* command = FindCommand(cmd);
  if (command == nullptr) {
    size_t len = Append(message, sizeof(message), 0, "unknown: ");
    Append(message, sizeof(message), len, cmd);
    out.Error(message, ErrorKind::kNotFound);
    return;
  }

  const Status status = command->handler(args, out);
  switch (status.code) {
    case StatusCode::kOk:
      out.Finish();
      break;
    case StatusCode::kUsage: {
      size_t len = Append(message, sizeof(message), 0, "usage: ");
      Append(message, sizeof(message), len, command->usage);
      out.Error(message, ErrorKind::kUsage);
      break;
    }
    case StatusCode::kError:
      out.Error(status.message, status.kind);
      break;
  }
}

void ShellMain(void* /*arg*/) {
  for (;;) {
    char line[128];
    ShellReadLine(line, sizeof(line));
    Execute(line);
    PrintPrompt();
  }
}

}  // namespace

size_t CommandCount() {
  size_t count = 0;
  for (const CommandTable* table : kTables) {
    count += table->count;
  }
  return count;
}

const Command& CommandAt(size_t index) {
  for (const CommandTable* table : kTables) {
    if (index < table->count) {
      return table->commands[index];
    }
    index -= table->count;
  }
  return kTables[0]->commands[0];
}

void ShellClearScreen() {
  if (g_console != nullptr) {
    g_console->Clear();
  }
}

void InitializeShell(Console* console) {
  g_console = console;
  InitializeReadLine(console);
  PrintPrompt();
  TaskCreate("shell", ShellMain, nullptr);
}

void ShellReadLine(char* line, size_t max) {
  for (;;) {
    KeyboardPoll();
    PollSerial();
    TimerPoll();
    if (ReadLineTryGetLine(line, max)) {
      return;
    }
    InterruptGuard guard;
    if (!ReadLineReady() && KeyboardQueueEmpty() && SerialRxEmpty() && !TimerBlinkDue()) {
      g_input_wait.Wait();
    }
  }
}

void ShellWake() {
  g_input_wait.WakeAll();
}
