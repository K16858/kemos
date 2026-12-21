#include <cstddef>
#include <cstring>

#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "install/install.hpp"
#include "shell/command.hpp"
#include "shell/shell.hpp"

namespace {

constexpr const char* kOsVersion = "0.1.0";

void HelpGroups(Output& out) {
  out.BeginStr("commands");
  for (size_t g = 0; g < CommandGroupCount(); ++g) {
    const CommandTable& table = CommandGroupTable(g);
    if (table.count == 0) {
      continue;
    }
    const char* name = CommandGroupName(g);
    out.StrChunk(name, strlen(name));
    out.StrChunk(":", 1);
    for (size_t i = 0; i < table.count; ++i) {
      out.StrChunk(" ", 1);
      out.StrChunk(table.commands[i].name, strlen(table.commands[i].name));
    }
    out.StrChunk("\n", 1);
  }
  const char* hint = "help <command> shows usage\n"
      "any other name runs the program of that name (/bin/<name> or an embedded"
      " one, see progs); a built-in of the same name wins, use run to force the program\n";
  out.StrChunk(hint, strlen(hint));
  out.EndStr();
}

void CommandInfo(Output& out, const Command& command) {
  out.Str("name", command.name);
  out.Str("description", command.description);
  out.Str("usage", command.usage);
}

Status CmdHelp(const char* args, Output& out) {
  if (args[0] != '\0') {
    for (size_t i = 0; i < CommandCount(); ++i) {
      if (StrEq(args, CommandAt(i).name)) {
        CommandInfo(out, CommandAt(i));
        return Ok();
      }
    }
    return Failure("no such command", ErrorKind::kNotFound);
  }
  if (!out.json()) {
    HelpGroups(out);
    return Ok();
  }
  out.BeginArray("commands");
  for (size_t i = 0; i < CommandCount(); ++i) {
    out.BeginObject();
    CommandInfo(out, CommandAt(i));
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
  out.Bool("live", BootedLive());
  if (!out.json()) {
    return Ok();
  }
  out.BeginArray("commands");
  for (size_t i = 0; i < CommandCount(); ++i) {
    const Command& command = CommandAt(i);
    out.BeginObject();
    CommandInfo(out, command);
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

Status CmdHistory(const char* args, Output& out) {
  if (*args != '\0') {
    return UsageError();
  }
  out.BeginArray("history");
  for (size_t i = 0; i < ReadLineHistoryCount(); ++i) {
    out.BeginObject();
    out.Uint("n", i + 1);
    out.Str("line", ReadLineHistoryAt(i));
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdSh(const char* args, Output& out) {
  if (args[0] == '\0' || strchr(args, ' ') != nullptr) {
    return UsageError();
  }
  size_t lines;
  const Status status = ShellRunScript(args, &lines);
  if (status.code == StatusCode::kOk) {
    out.Uint("lines", lines);
  }
  return status;
}

const Command kCommands[] = {
    {"help", "list commands or show one command's usage", "help [command]",
     CmdHelp},
    {"hello", "show OS version, protocol version and commands", "hello",
     CmdHello},
    {"mode", "switch the serial protocol mode", "mode machine|human",
     CmdMode},
    {"clear", "clear the screen", "clear", CmdClear},
    {"echo", "print arguments", "echo [text]", CmdEcho},
    {"sh", "run the commands of a script file (# comments; stops at the first failing line)",
     "sh FILE", CmdSh},
    {"history", "list the commands typed at the console", "history",
     CmdHistory},
    {"uptime", "show time since boot", "uptime", CmdUptime},
    {"sleep", "wait for N seconds", "sleep <seconds>", CmdSleep},
};

}  // namespace

const CommandTable kSysCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
