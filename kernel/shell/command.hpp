#pragma once

#include <cstddef>

#include "shell/output.hpp"

enum class StatusCode { kOk, kUsage, kError };

struct Status {
  StatusCode code;
  const char* message;
  ErrorKind kind;
};

constexpr Status Ok() { return {StatusCode::kOk, nullptr, ErrorKind::kFailed}; }
constexpr Status UsageError() {
  return {StatusCode::kUsage, nullptr, ErrorKind::kUsage};
}
constexpr Status Failure(const char* message,
                         ErrorKind kind = ErrorKind::kFailed) {
  return {StatusCode::kError, message, kind};
}

// args has the --json flag already removed. A handler returning a non-ok
// status must not have written any structured output yet.
using CommandHandler = Status (*)(const char* args, Output& out);

struct Command {
  const char* name;
  const char* description;
  const char* usage;
  CommandHandler handler;
};

struct CommandTable {
  const Command* commands;
  size_t count;
};

extern const CommandTable kSysCommands;
extern const CommandTable kMemCommands;
extern const CommandTable kDebugCommands;
extern const CommandTable kAcpiCommands;
extern const CommandTable kApicCommands;
extern const CommandTable kTimeCommands;
extern const CommandTable kPciCommands;
extern const CommandTable kNetCommands;
extern const CommandTable kUsbCommands;
extern const CommandTable kI2cCommands;
extern const CommandTable kDiskCommands;
extern const CommandTable kInstallCommands;
extern const CommandTable kTaskCommands;
extern const CommandTable kProcCommands;
extern const CommandTable kFsCommands;
extern const CommandTable kDisplayCommands;
extern const CommandTable kEditionCommands;
extern const char* const kEditionName;
extern const CommandTable kRandomCommands;
extern const CommandTable kJsonCommands;
extern const CommandTable kConfigCommands;
extern const CommandTable kSvcCommands;
extern const CommandTable kInputCommands;
extern const CommandTable kPowerCommands;

size_t CommandCount();
const Command& CommandAt(size_t index);
const Command* ShellFindCommand(const char* name);
size_t CommandGroupCount();
const char* CommandGroupName(size_t group);
const CommandTable& CommandGroupTable(size_t group);
void ShellClearScreen();

inline bool StrEq(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}
