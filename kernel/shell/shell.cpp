#include "shell/shell.hpp"

#include <cstddef>
#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "drivers/serial.hpp"
#include "fs/vfs.hpp"
#include "input/keyboard.hpp"
#include "input/keyboard_queue.hpp"
#include "input/readline.hpp"
#include "proc/process.hpp"
#include "proc/programs.hpp"
#include "interrupt/timer.hpp"
#include "shell/command.hpp"
#include "shell/machine.hpp"
#include "shell/pipeline.hpp"
#include "shell/program_policy.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

struct Group {
  const char* name;
  const CommandTable* table;
};

const Group kGroups[] = {
    {"system", &kSysCommands},
    {"memory", &kMemCommands},
    {"debug", &kDebugCommands},
    {"acpi", &kAcpiCommands},
    {"apic", &kApicCommands},
    {"power", &kPowerCommands},
    {"time", &kTimeCommands},
    {"input", &kInputCommands},
    {"pci", &kPciCommands},
    {"network", &kNetCommands},
    {"usb", &kUsbCommands},
    {"i2c", &kI2cCommands},
    {"disk", &kDiskCommands},
    {"install", &kInstallCommands},
    {"task", &kTaskCommands},
    {"process", &kProcCommands},
    {"files", &kFsCommands},
    {"display", &kDisplayCommands},
    {"gui", &kEditionCommands},
    {"random", &kRandomCommands},
    {"test", &kJsonCommands},
    {"config", &kConfigCommands},
    {"service", &kSvcCommands},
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

}  // namespace

const Command* ShellFindCommand(const char* name) {
  for (const Group& group : kGroups) {
    for (size_t i = 0; i < group.table->count; ++i) {
      if (StrEq(name, group.table->commands[i].name)) {
        return &group.table->commands[i];
      }
    }
  }
  return nullptr;
}

namespace {

WaitQueue g_input_wait;

constexpr size_t kLineMax = 4096;
constexpr int kModeNone = -1;

int g_mode_request = kModeNone;

char g_last_error[128];

void Fail(Output& out, const char* message, ErrorKind kind) {
  Append(g_last_error, sizeof(g_last_error), 0, message);
  out.Error(message, kind);
}

bool Report(const Status& status, const char* usage, Output& out) {
  char message[96];
  switch (status.code) {
    case StatusCode::kOk:
      out.Finish();
      return true;
    case StatusCode::kUsage: {
      size_t len = Append(message, sizeof(message), 0, "usage: ");
      Append(message, sizeof(message), len, usage);
      Fail(out, message, ErrorKind::kUsage);
      return false;
    }
    case StatusCode::kError:
      Fail(out, status.message, status.kind);
      return false;
  }
  return false;
}

bool Dispatch(const char* cmd, const char* args, Output& out) {
  const Command* command = ShellFindCommand(cmd);
  if (command == nullptr) {
    char message[96];
    size_t len = Append(message, sizeof(message), 0, "unknown: ");
    Append(message, sizeof(message), len, cmd);
    Fail(out, message, ErrorKind::kNotFound);
    return false;
  }
  return Report(command->handler(args, out), command->usage, out);
}

// Runs one command line (without --json); returns whether it succeeded.
bool RunLine(char* line, bool machine, Output& out) {
  Pipeline pipeline;
  if (const char* error = PipelineParse(line, &pipeline)) {
    Fail(out, error, ErrorKind::kUsage);
    return false;
  }
  if (!pipeline.plain()) {
    return Report(RunPipeline(pipeline, out), nullptr, out);
  }

  char cmd[32];
  const char* args = SplitLine(pipeline.stages[0].text, cmd, sizeof(cmd));
  if (cmd[0] == '\0') {
    if (machine) {
      Fail(out, "empty command", ErrorKind::kUsage);
    }
    return !machine;
  }
  if (ShellFindCommand(cmd) == nullptr) {
    return Report(RunProgram(pipeline.stages[0].text, nullptr, true, out),
                  nullptr, out);
  }
  return Dispatch(cmd, args, out);
}

void Execute(char* line, bool machine, int64_t id) {
  const bool json = ExtractJsonFlag(line);
  Output out = machine ? Output::Machine(id) : Output(json);
  RunLine(line, machine, out);
}

constexpr uint32_t kScriptMax = 64 * 1024;
char g_script[kScriptMax];
char g_script_error[160];
bool g_script_busy;

char* TrimLine(char* line) {
  while (*line == ' ' || *line == '\t') {
    ++line;
  }
  size_t n = strlen(line);
  while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t' ||
                   line[n - 1] == '\r')) {
    line[--n] = '\0';
  }
  return line;
}

Status ScriptFailure(size_t number, const char* message, ErrorKind kind) {
  snprintk(g_script_error, sizeof(g_script_error), "line %lu: %s",
           static_cast<unsigned long>(number), message);
  return Failure(g_script_error, kind);
}

// "<id> <command line>" を解釈して実行し、応答フレームを1つ返す
void ExecuteRequest(char* line, bool too_long) {
  int64_t id = 0;
  size_t digits = 0;
  while (line[digits] >= '0' && line[digits] <= '9' && digits < 18) {
    id = id * 10 + (line[digits] - '0');
    ++digits;
  }
  if (digits == 0 || (line[digits] != ' ' && line[digits] != '\0')) {
    Output::Machine(-1).Error("bad request: expected '<id> <command>'",
                              ErrorKind::kUsage);
  } else if (too_long) {
    Output::Machine(id).Error("request too long", ErrorKind::kUsage);
  } else {
    Execute(line + digits, true, id);
  }
  MachineEndResponse();
}

void ApplyModeRequest() {
  const int request = g_mode_request;
  g_mode_request = kModeNone;
  if (request == 1) {
    MachineEnter();
  } else if (request == 0) {
    MachineLeave();
  }
}

void PollSerial() {
  char c;
  if (MachineActive()) {
    while (!MachineLineReady() && SerialRxPop(&c)) {
      MachineFeed(c);
    }
    return;
  }
  if (ReadLineRaw()) {
    while (ReadLineRawSpace() > 0 && SerialRxPop(&c)) {
      ReadLinePushRaw(c);
    }
    return;
  }
  while (!ReadLineReady() && SerialRxPop(&c)) {
    if (c == '\r') {
      c = '\n';
    } else if (c == 0x7f) {
      c = '\b';
    }
    ReadLinePushChar(c);
  }
}

bool InputPending(bool machine_requests) {
  return (machine_requests ? MachineLineReady() : ReadLineReady()) ||
         !KeyboardQueueEmpty() || (!SerialRxEmpty() && (machine_requests || !MachineActive())) ||
         TimerBlinkDue();
}

char g_line[kLineMax];

constexpr char kProfilePath[] = "/etc/profile";

void RunProfile() {
  VfsStatInfo info;
  const FsError e = VfsStat(kProfilePath, &info);
  if (e == FsError::kNotFound) {
    return;
  }
  if (e != FsError::kOk) {
    printk("boot: profile: %s\n", FsErrorMessage(e));
    return;
  }
  printk("boot: profile %s\n", kProfilePath);
  size_t lines;
  const Status status = ShellRunScript(kProfilePath, &lines);
  if (status.code == StatusCode::kOk) {
    printk("boot: profile done, %lu commands\n", static_cast<unsigned long>(lines));
  } else {
    printk("boot: profile failed, %s\n", status.message);
  }
}

constexpr uint32_t kRestartDelayMs = 100;

// Runs the console shell until a mode switch is requested; restarts it when it
// exits or faults.
void SuperviseUserShell() {
  const Program* program = FindProgram(kShellProgram);
  const char* const argv[] = {kShellProgram};
  for (;;) {
    const char* error;
    const int pid = ProcessSpawn(program->name, program->begin, program->size(),
                                 1, argv, false, nullptr, nullptr, &error,
                                 nullptr, true);
    if (pid < 0) {
      printk("shell: cannot start: %s\n", error);
    } else {
      ProcessResult result{};
      ProcessWait(static_cast<uint32_t>(pid), &result);
      if (g_mode_request != kModeNone) {
        return;
      }
      printk("shell: exited with code %d, restarting\n", result.exit_code);
    }
    SleepMs(kRestartDelayMs);
  }
}

WaitQueue g_start_wait;
volatile bool g_started;

void ShellMain(void* /*arg*/) {
  {
    InterruptGuard guard;
    if (!g_started) {
      g_start_wait.Wait(false);
    }
  }
  RunProfile();
  for (;;) {
    if (!MachineActive()) {
      SuperviseUserShell();
      ApplyModeRequest();
      continue;
    }
    KeyboardPoll();
    PollSerial();
    TimerPoll();
    bool too_long;
    if (MachineTryGetLine(g_line, sizeof(g_line), &too_long)) {
      ExecuteRequest(g_line, too_long);
    } else {
      InterruptGuard guard;
      if (!InputPending(true)) {
        g_input_wait.Wait(true);
      }
      continue;
    }
    ApplyModeRequest();
  }
}

}  // namespace

size_t CommandCount() {
  size_t count = 0;
  for (const Group& group : kGroups) {
    count += group.table->count;
  }
  return count;
}

const Command& CommandAt(size_t index) {
  for (const Group& group : kGroups) {
    if (index < group.table->count) {
      return group.table->commands[index];
    }
    index -= group.table->count;
  }
  return kGroups[0].table->commands[0];
}

size_t CommandGroupCount() {
  return sizeof(kGroups) / sizeof(kGroups[0]);
}

const char* CommandGroupName(size_t group) {
  return kGroups[group].name;
}

const CommandTable& CommandGroupTable(size_t group) {
  return *kGroups[group].table;
}

void ShellClearScreen() {
  GetLogConsole()->Clear();
}

void InitializeShell(Console* console) {
  InitializeReadLine(console);
  TaskCreate("shell", ShellMain, nullptr);
}

void ShellStart() {
  g_started = true;
  g_start_wait.WakeAll();
}

bool ShellReadLine(char* line, size_t max) {
  for (;;) {
    KeyboardPoll();
    PollSerial();
    TimerPoll();
    bool too_long;
    if (ReadLineTryGetLine(line, max, &too_long)) {
      return !too_long;
    }
    if (TaskKillRequested()) {
      line[0] = '\0';
      return true;
    }
    InterruptGuard guard;
    if (!InputPending(false)) {
      g_input_wait.Wait(true);
    }
  }
}

size_t ShellReadRaw(char* buf, size_t max) {
  for (;;) {
    KeyboardPoll();
    PollSerial();
    TimerPoll();
    const size_t n = ReadLineRawPop(buf, max);
    if (n > 0 || TaskKillRequested()) {
      return n;
    }
    InterruptGuard guard;
    if (!InputPending(false)) {
      g_input_wait.Wait(true);
    }
  }
}

bool ShellRunUser(char* line, FdEntry* sink) {
  const bool json = ExtractJsonFlag(line);
  char cmd[32];
  const char* args = SplitLine(line, cmd, sizeof(cmd));
  Output out(json && sink == nullptr);
  bool ok;
  if (sink == nullptr) {
    ok = Dispatch(cmd, args, out);
  } else {
    const Command* command = ShellFindCommand(cmd);
    if (command == nullptr) {
      Fail(out, "unknown command", ErrorKind::kNotFound);
      return false;
    }
    FdSink state{sink, false, nullptr};
    Output body = Output::Sink(FdSinkWrite, &state);
    Status status = command->handler(args, body);
    if (status.code == StatusCode::kOk && state.error != nullptr) {
      status = Failure(state.error, ErrorKind::kIo);
    }
    ok = Report(status, command->usage, out);
  }
  if (g_mode_request == 0) {
    g_mode_request = kModeNone;
  }
  return ok;
}

bool ShellMachineRequested() {
  return g_mode_request == 1;
}

bool ShellRunCaptured(char* line, char* buf, size_t cap, size_t* len) {
  char cmd[32];
  char* args = SplitLine(line, cmd, sizeof(cmd));
  ExtractJsonFlag(args);
  Output out = Output::Capture(buf, cap);
  const char* refusal = ProgramOriginRefusal(cmd, args);
  if (cmd[0] == '\0') {
    out.Error("empty command", ErrorKind::kUsage);
  } else if (refusal != nullptr) {
    out.Error(refusal, ErrorKind::kRefused);
  } else {
    Dispatch(cmd, args, out);
  }
  *len = out.captured();
  return !out.overflowed();
}

Status ShellRunScript(const char* path, size_t* lines) {
  if (g_script_busy) {
    return Failure("a script cannot start another script", ErrorKind::kBusy);
  }
  uint32_t size;
  const FsError e = VfsReadFile(path, g_script, kScriptMax - 1, &size);
  if (e != FsError::kOk) {
    return Failure(FsErrorMessage(e), e == FsError::kNotFound
                                          ? ErrorKind::kNotFound
                                          : ErrorKind::kFailed);
  }
  g_script[size] = '\0';
  g_script_busy = true;
  *lines = 0;
  Status result = Ok();
  size_t number = 0;
  for (char* p = g_script; *p != '\0' && result.code == StatusCode::kOk;) {
    char* end = strchr(p, '\n');
    char* next = end != nullptr ? end + 1 : p + strlen(p);
    if (end != nullptr) {
      *end = '\0';
    }
    ++number;
    char* line = TrimLine(p);
    p = next;
    if (*line == '\0' || *line == '#') {
      continue;
    }
    if (strlen(line) >= kLineMax) {
      result = ScriptFailure(number, "line too long", ErrorKind::kUsage);
      break;
    }
    ExtractJsonFlag(line);
    Output out(false);
    g_last_error[0] = '\0';
    if (RunLine(line, true, out)) {
      ++*lines;
    } else {
      result = ScriptFailure(number, g_last_error, ErrorKind::kFailed);
    }
  }
  g_script_busy = false;
  return result;
}

void ShellRequestMode(bool machine) {
  g_mode_request = machine ? 1 : 0;
}

void ShellWake() {
  g_input_wait.WakeAll();
}
