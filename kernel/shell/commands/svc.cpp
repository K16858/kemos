#include <cstring>

#include "shell/bdf.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"
#include "svc/svc.hpp"

namespace {

constexpr size_t kArgMax = 8;

struct Args {
  char text[256];
  char* word[kArgMax];
  int count;
};

bool Split(const char* args, Args* a) {
  if (strlen(args) >= sizeof(a->text)) {
    return false;
  }
  strcpy(a->text, args);
  a->count = 0;
  for (char* p = a->text; *p != '\0';) {
    if (*p == ' ') {
      *p++ = '\0';
      continue;
    }
    if (a->count == static_cast<int>(kArgMax)) {
      return false;
    }
    a->word[a->count++] = p;
    while (*p != '\0' && *p != ' ') {
      ++p;
    }
  }
  return true;
}

bool ParseUint32(const char* s, uint32_t* value) {
  if (*s == '\0') {
    return false;
  }
  uint64_t v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9' || (v = v * 10 + (*s - '0')) > 0xffffffffull) {
      return false;
    }
  }
  *value = static_cast<uint32_t>(v);
  return true;
}

Status ToStatus(const SvcError& error) {
  return error.message == nullptr ? Ok() : Failure(error.message, error.kind);
}

const char* StateName(SvcState state) {
  switch (state) {
    case SvcState::kStopped:
      return "stopped";
    case SvcState::kCommitted:
      return "committed";
    case SvcState::kTrial:
      return "trial";
  }
  return "";
}

void PutInfo(Output& out, const SvcInfo& s) {
  out.Str("name", s.name);
  out.Str("state", StateName(s.state));
  out.Bool("enabled", s.enabled);
  if (s.has_device) {
    char device[8];
    snprintk(device, sizeof(device), "%02x:%02x.%x", s.bus, s.device,
             s.function);
    out.Str("device", device);
  }
  if (s.committed[0] != '\0') {
    out.Str("committed", s.committed);
  }
  if (s.trial[0] != '\0') {
    out.Str("trial", s.trial);
    out.Uint("watchdog_ms", s.watchdog_ms);
  }
  if (s.state != SvcState::kStopped) {
    out.Uint("pid", s.pid);
  }
  if (s.last_result[0] != '\0') {
    out.Str("last_result", s.last_result);
  }
}

// svc add <name> <path> [--device <bus:dev.fn>]
Status Add(const Args& a, Output&) {
  unsigned bus = 0, dev = 0, fn = 0;
  const bool has_device = a.count == 4;
  if (a.count != 2 && !has_device) {
    return UsageError();
  }
  if (has_device) {
    const char* p = a.word[3];
    if (strcmp(a.word[2], "--device") != 0 || !ParseBdf(&p, &bus, &dev, &fn) ||
        *p != '\0') {
      return UsageError();
    }
  }
  return ToStatus(SvcAdd(a.word[0], a.word[1], has_device, bus, dev, fn));
}

// svc trial <name> <path> <watchdog_ms>
Status Trial(const Args& a, Output&) {
  uint32_t watchdog_ms;
  if (a.count != 3 || !ParseUint32(a.word[2], &watchdog_ms)) {
    return UsageError();
  }
  return ToStatus(SvcTrial(a.word[0], a.word[1], watchdog_ms));
}

// svc commit <name> [approve]
Status Commit(const Args& a, Output&) {
  const bool approved = a.count == 2 && strcmp(a.word[1], "approve") == 0;
  if (a.count < 1 || a.count > 2 || (a.count == 2 && !approved)) {
    return UsageError();
  }
  return ToStatus(SvcCommit(a.word[0], approved));
}

Status StatusCmd(const Args& a, Output& out) {
  if (a.count != 1) {
    return UsageError();
  }
  SvcInfo info;
  if (!SvcGet(a.word[0], &info)) {
    return Failure("no such service", ErrorKind::kNotFound);
  }
  PutInfo(out, info);
  return Ok();
}

Status ListCmd(const Args& a, Output& out) {
  if (a.count != 0) {
    return UsageError();
  }
  out.BeginArray("services");
  SvcInfo info;
  for (size_t i = 0; SvcGetAt(i, &info); ++i) {
    out.BeginObject();
    PutInfo(out, info);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

// svc log [name]
Status LogCmd(const Args& a, Output& out) {
  if (a.count > 1) {
    return UsageError();
  }
  SvcEvent ev;
  out.BeginArray("events");
  for (size_t i = 0; SvcLogAt(i, &ev); ++i) {
    if (a.count == 1 && strcmp(ev.name, a.word[0]) != 0) {
      continue;
    }
    out.BeginObject();
    out.Uint("uptime_ms", ev.uptime_ms);
    out.Time("time", ev.unix_seconds);
    out.Str("name", ev.name);
    out.Str("event", ev.event);
    out.Str("detail", ev.detail);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

template <SvcError (*Op)(const char*)>
Status ByName(const Args& a, Output&) {
  return a.count == 1 ? ToStatus(Op(a.word[0])) : UsageError();
}

template <bool kEnabled>
Status Enable(const Args& a, Output&) {
  return a.count == 1 ? ToStatus(SvcSetEnabled(a.word[0], kEnabled))
                      : UsageError();
}

struct Sub {
  const char* name;
  Status (*handler)(const Args&, Output&);
};

const Sub kSubs[] = {
    {"list", ListCmd},          {"status", StatusCmd},
    {"log", LogCmd},            {"add", Add},
    {"trial", Trial},           {"commit", Commit},
    {"start", ByName<SvcStart>}, {"stop", ByName<SvcStop>},
    {"enable", Enable<true>},   {"disable", Enable<false>},
};

Status CmdSvc(const char* args, Output& out) {
  Args a;
  if (!Split(args, &a) || a.count == 0) {
    return UsageError();
  }
  for (const Sub& sub : kSubs) {
    if (strcmp(a.word[0], sub.name) == 0) {
      --a.count;
      for (int i = 0; i < a.count; ++i) {
        a.word[i] = a.word[i + 1];
      }
      return sub.handler(a, out);
    }
  }
  return UsageError();
}

const Command kCommands[] = {
    {"svc", "manage services with trial/commit versions",
     "svc list|status <name>|log [name]|add <name> <path> [--device <bus:dev.fn>]|"
     "trial <name> <path> <watchdog_ms>|commit <name> [approve]|"
     "start|stop|enable|disable <name>",
     CmdSvc},
};

}  // namespace

const CommandTable kSvcCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
