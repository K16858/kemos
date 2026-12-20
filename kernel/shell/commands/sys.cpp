#include <cstddef>
#include <cstring>

#include "interrupt/timer.hpp"
#include "shell/command.hpp"
#include "shell/shell.hpp"

namespace {

constexpr const char* kOsVersion = "0.1.0";

Status CmdHelp(const char* /*args*/, Output& out) {
  out.BeginArray("commands");
  for (size_t i = 0; i < CommandCount(); ++i) {
    const Command& command = CommandAt(i);
    out.BeginObject();
    out.Str("name", command.name);
    out.Str("description", command.description);
    out.Str("usage", command.usage);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

constexpr unsigned kProtocolVersion = 1;

Status CmdHello(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  out.Str("name", "KEMOS");
  out.Str("version", kOsVersion);
  out.Uint("protocol", kProtocolVersion);
  out.Str("edition", kEditionName);
  out.BeginArray("commands");
  for (size_t i = 0; i < CommandCount(); ++i) {
    const Command& command = CommandAt(i);
    out.BeginObject();
    out.Str("name", command.name);
    out.Str("description", command.description);
    out.Str("usage", command.usage);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdMode(const char* args, Output& out) {
  if (StrEq(args, "machine")) {
    ShellRequestMode(true);
  } else if (StrEq(args, "human")) {
    ShellRequestMode(false);
  } else {
    return UsageError();
  }
  out.Str("mode", args);
  return Ok();
}

Status CmdClear(const char* /*args*/, Output& /*out*/) {
  ShellClearScreen();
  return Ok();
}

Status CmdEcho(const char* args, Output& out) {
  out.BeginStr("text");
  out.StrChunk(args, strlen(args));
  out.EndStr();
  return Ok();
}

Status CmdUptime(const char* /*args*/, Output& out) {
  const uint64_t ticks = TimerGetTicks();
  const uint32_t freq = TimerFrequency();
  out.Uint("ticks", ticks);
  out.Uint("frequency_hz", freq);
  out.Uint("ms", ticks * 1000 / freq);
  return Ok();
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

Status CmdSleep(const char* args, Output& out) {
  unsigned sec = 0;
  if (!ParseUint(args, &sec)) {
    return UsageError();
  }
  SleepMs(sec * 1000u);
  out.Uint("seconds", sec);
  return Ok();
}

const Command kCommands[] = {
    {"help", "list commands", "help", CmdHelp},
    {"hello", "show OS version, protocol version and commands", "hello",
     CmdHello},
    {"mode", "switch the serial protocol mode", "mode machine|human",
     CmdMode},
    {"clear", "clear the screen", "clear", CmdClear},
    {"echo", "print arguments", "echo [text]", CmdEcho},
    {"uptime", "show time since boot", "uptime", CmdUptime},
    {"sleep", "wait for N seconds", "sleep <seconds>", CmdSleep},
};

}  // namespace

const CommandTable kSysCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
