#include <cstddef>

#include "interrupt/timer.hpp"
#include "shell/command.hpp"

namespace {

Status CmdHelp(const char* /*args*/, Output& out) {
  out.BeginArray("commands");
  for (size_t i = 0; i < CommandCount(); ++i) {
    const Command& command = CommandAt(i);
    PrintPadded(out, command.name, 8);
    out.Text("%s\n", command.description);
    out.BeginObject();
    out.Str("name", command.name);
    out.Str("description", command.description);
    out.Str("usage", command.usage);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdClear(const char* /*args*/, Output& /*out*/) {
  ShellClearScreen();
  return Ok();
}

Status CmdEcho(const char* args, Output& out) {
  out.Text("%s\n", args);
  out.Str("text", args);
  return Ok();
}

Status CmdUptime(const char* /*args*/, Output& out) {
  const uint64_t ticks = TimerGetTicks();
  const uint32_t freq = TimerFrequency();
  const unsigned sec = static_cast<unsigned>(ticks / freq);
  const unsigned frac = static_cast<unsigned>((ticks % freq) * 100 / freq);
  out.Text("uptime: %u.%02u s (%u ticks)\n", sec, frac,
           static_cast<unsigned>(ticks));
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
    {"clear", "clear the screen", "clear", CmdClear},
    {"echo", "print arguments", "echo [text]", CmdEcho},
    {"uptime", "show time since boot", "uptime", CmdUptime},
    {"sleep", "wait for N seconds", "sleep <seconds>", CmdSleep},
};

}  // namespace

const CommandTable kSysCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
