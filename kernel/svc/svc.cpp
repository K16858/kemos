#include "svc/svc.hpp"

#include <cstring>

#include "drivers/rtc.hpp"
#include "interrupt/timer.hpp"
#include "lib/config.hpp"
#include "pci/pci.hpp"
#include "proc/process.hpp"
#include "shell/bdf.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr const char* kDir = "/svc";
constexpr const char* kStatePath = "/svc/services.txt";
constexpr const char* kLogPath = "/svc/log.txt";
constexpr const char* kApprovalKey = "svc_commit_approval";
constexpr size_t kStateMax = 4096;
constexpr uint32_t kPollMs = 50;

struct Service {
  char name[kSvcNameMax];
  SvcState state;
  bool enabled;
  bool has_device;
  uint8_t bus;
  uint8_t device;
  uint8_t function;
  char committed[kVfsPathMax];
  char trial[kVfsPathMax];
  uint32_t watchdog_ms;
  uint32_t pid;
  char last_result[kSvcResultMax];
};

Mutex g_lock;
Service g_services[kSvcMaxServices];
size_t g_count;
SvcEvent g_log[kSvcLogMax];
size_t g_log_total;
char g_state_buf[kStateMax];
char g_message[96];

SvcError Fail(const char* message, ErrorKind kind = ErrorKind::kFailed) {
  return {message, kind};
}

SvcError Ok() { return {nullptr, ErrorKind::kFailed}; }

Service* Find(const char* name) {
  for (size_t i = 0; i < g_count; ++i) {
    if (strcmp(g_services[i].name, name) == 0) {
      return &g_services[i];
    }
  }
  return nullptr;
}

bool ValidName(const char* name) {
  const size_t n = strlen(name);
  if (n == 0 || n >= kSvcNameMax) {
    return false;
  }
  for (size_t i = 0; i < n; ++i) {
    const char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
          c == '_')) {
      return false;
    }
  }
  return true;
}

bool ValidPath(const char* path) {
  return path[0] == '/' && strlen(path) < kVfsPathMax;
}

const char* EnsureDir() {
  VfsStatInfo info;
  FsError e = VfsStat(kDir, &info);
  if (e == FsError::kNotFound) {
    e = VfsMkdir(kDir);
  }
  return e == FsError::kOk ? nullptr : FsErrorMessage(e);
}

void AppendLog(const SvcEvent& ev) {
  char line[kSvcNameMax + kSvcEventMax + kSvcDetailMax + 48];
  const int n = snprintk(line, sizeof(line), "%lu %lu %s %s %s\n",
                         ev.uptime_ms, ev.unix_seconds, ev.name, ev.event,
                         ev.detail);
  const char* error = EnsureDir();
  if (error == nullptr) {
    int fd;
    FsError e = VfsOpen(kLogPath, kVfsWrite | kVfsCreate | kVfsAppend, &fd);
    if (e == FsError::kOk) {
      uint32_t done;
      e = VfsWrite(fd, line, n, &done);
      VfsClose(fd);
    }
    if (e != FsError::kOk) {
      error = FsErrorMessage(e);
    }
  }
  if (error != nullptr) {
    printk("svc: cannot write %s: %s\n", kLogPath, error);
  }
}

void Record(Service& s, const char* event, const char* detail) {
  SvcEvent& ev = g_log[g_log_total++ % kSvcLogMax];
  ev.uptime_ms = TimerGetTicks() * 1000 / TimerFrequency();
  ev.unix_seconds = WallClockSynced() ? WallClockUnixSeconds() : 0;
  snprintk(ev.name, sizeof(ev.name), "%s", s.name);
  snprintk(ev.event, sizeof(ev.event), "%s", event);
  snprintk(ev.detail, sizeof(ev.detail), "%s", detail);
  snprintk(s.last_result, sizeof(s.last_result), "%s: %s", event, detail);
  printk("svc: %s %s %s\n", s.name, event, detail);
  AppendLog(ev);
}

const char* Save() {
  const char* error = EnsureDir();
  if (error != nullptr) {
    return error;
  }
  size_t len = 0;
  for (size_t i = 0; i < g_count; ++i) {
    const Service& s = g_services[i];
    char device[8] = "-";
    if (s.has_device) {
      snprintk(device, sizeof(device), "%02x:%02x.%x", s.bus, s.device,
               s.function);
    }
    len += snprintk(g_state_buf + len, kStateMax - len, "%s %d %s %s\n", s.name,
                    s.enabled ? 1 : 0, device,
                    s.committed[0] != '\0' ? s.committed : "-");
  }
  const FsError e = VfsWriteFile(kStatePath, g_state_buf, len);
  return e == FsError::kOk ? nullptr : FsErrorMessage(e);
}

char* NextField(char** cursor) {
  char* p = *cursor;
  while (*p == ' ') {
    ++p;
  }
  if (*p == '\0') {
    return nullptr;
  }
  char* field = p;
  while (*p != '\0' && *p != ' ') {
    ++p;
  }
  if (*p != '\0') {
    *p++ = '\0';
  }
  *cursor = p;
  return field;
}

bool ParseLine(char* line) {
  char* name = NextField(&line);
  char* enabled = NextField(&line);
  char* device = NextField(&line);
  char* committed = NextField(&line);
  if (committed == nullptr || NextField(&line) != nullptr ||
      !ValidName(name) || Find(name) != nullptr || g_count == kSvcMaxServices ||
      (strcmp(enabled, "0") != 0 && strcmp(enabled, "1") != 0)) {
    return false;
  }
  Service& s = g_services[g_count];
  memset(&s, 0, sizeof(s));
  snprintk(s.name, sizeof(s.name), "%s", name);
  s.enabled = enabled[0] == '1';
  if (strcmp(device, "-") != 0) {
    const char* p = device;
    unsigned bus, dev, fn;
    if (!ParseBdf(&p, &bus, &dev, &fn) || *p != '\0') {
      return false;
    }
    s.has_device = true;
    s.bus = bus;
    s.device = dev;
    s.function = fn;
  }
  if (strcmp(committed, "-") != 0) {
    if (!ValidPath(committed)) {
      return false;
    }
    snprintk(s.committed, sizeof(s.committed), "%s", committed);
  }
  ++g_count;
  return true;
}

const char* Load() {
  uint32_t size = 0;
  const FsError e = VfsReadFile(kStatePath, g_state_buf, kStateMax - 1, &size);
  if (e == FsError::kNotFound) {
    return nullptr;
  }
  if (e != FsError::kOk) {
    return FsErrorMessage(e);
  }
  g_state_buf[size] = '\0';
  for (char* line = g_state_buf; *line != '\0';) {
    char* end = line;
    while (*end != '\0' && *end != '\n') {
      ++end;
    }
    const bool last = *end == '\0';
    *end = '\0';
    if (!ParseLine(line)) {
      g_count = 0;
      return "malformed /svc/services.txt";
    }
    line = last ? end : end + 1;
  }
  return nullptr;
}

const char* Spawn(Service& s, const char* path, SvcState state) {
  const PciDevice* grant = nullptr;
  if (s.has_device) {
    grant = PciFindDevice(0, s.bus, s.device, s.function);
    if (grant == nullptr) {
      return "no such device";
    }
  }
  const char* argv[] = {path};
  const char* error = nullptr;
  const int pid =
      ProcessSpawnFile(path, 1, argv, false, nullptr, nullptr, &error, grant);
  if (pid < 0) {
    return error;
  }
  s.pid = pid;
  s.state = state;
  return nullptr;
}

const char* StartCommitted(Service& s) {
  const char* error = Spawn(s, s.committed, SvcState::kCommitted);
  if (error != nullptr) {
    Record(s, "start_fail", error);
  } else {
    Record(s, "start", s.committed);
  }
  return error;
}

void Reap(Service& s) {
  ProcessResult result;
  TaskKill(s.pid);
  ProcessWait(s.pid, &result);
  s.pid = 0;
  s.state = SvcState::kStopped;
}

void TrialFailed(Service& s, const char* reason) {
  s.trial[0] = '\0';
  Record(s, "trial_fail", reason);
  if (s.committed[0] == '\0') {
    Record(s, "revert", "no committed version, stopped");
    return;
  }
  Record(s, "revert", s.committed);
  StartCommitted(s);
}

void Check(Service& s) {
  ProcessStatus status;
  if (!ProcessPoll(s.pid, &status)) {
    return;
  }
  char reason[kSvcDetailMax];
  if (status.exited) {
    ProcessResult result;
    ProcessWait(s.pid, &result);
    snprintk(reason, sizeof(reason), status.faulted ? "fault, exit %d" : "exit %d",
             status.exit_code);
    const bool trial = s.state == SvcState::kTrial;
    s.pid = 0;
    s.state = SvcState::kStopped;
    if (trial) {
      TrialFailed(s, reason);
    } else {
      Record(s, "died", reason);
    }
    return;
  }
  const uint64_t limit = static_cast<uint64_t>(s.watchdog_ms) *
                         TimerFrequency() / 1000;
  if (s.state == SvcState::kTrial &&
      TimerGetTicks() - status.heartbeat_tick > limit) {
    Reap(s);
    snprintk(reason, sizeof(reason), "no heartbeat for %u ms", s.watchdog_ms);
    TrialFailed(s, reason);
  }
}

void MonitorMain(void*) {
  for (;;) {
    SleepMs(kPollMs);
    MutexLock lock(g_lock);
    for (size_t i = 0; i < g_count; ++i) {
      if (g_services[i].state != SvcState::kStopped) {
        Check(g_services[i]);
      }
    }
  }
}

void CopyInfo(const Service& s, SvcInfo* out) {
  snprintk(out->name, sizeof(out->name), "%s", s.name);
  out->state = s.state;
  out->enabled = s.enabled;
  out->has_device = s.has_device;
  out->bus = s.bus;
  out->device = s.device;
  out->function = s.function;
  snprintk(out->committed, sizeof(out->committed), "%s", s.committed);
  snprintk(out->trial, sizeof(out->trial), "%s", s.trial);
  out->watchdog_ms = s.watchdog_ms;
  out->pid = s.pid;
  snprintk(out->last_result, sizeof(out->last_result), "%s", s.last_result);
}

SvcError Unknown() { return Fail("no such service", ErrorKind::kNotFound); }

SvcError SaveResult() {
  const char* error = Save();
  return error == nullptr ? Ok() : Fail(error, ErrorKind::kIo);
}

}  // namespace

void SvcInit() {
  printk("boot: svc\n");
  {
    MutexLock lock(g_lock);
    const char* error = Load();
    if (error != nullptr) {
      printk("svc: cannot load state: %s\n", error);
    }
    for (size_t i = 0; i < g_count; ++i) {
      if (g_services[i].enabled && g_services[i].committed[0] != '\0') {
        StartCommitted(g_services[i]);
      }
    }
  }
  TaskCreate("svcmon", MonitorMain, nullptr);
}

bool SvcGet(const char* name, SvcInfo* out) {
  MutexLock lock(g_lock);
  const Service* s = Find(name);
  if (s == nullptr) {
    return false;
  }
  CopyInfo(*s, out);
  return true;
}

bool SvcGetAt(size_t index, SvcInfo* out) {
  MutexLock lock(g_lock);
  if (index >= g_count) {
    return false;
  }
  CopyInfo(g_services[index], out);
  return true;
}

bool SvcLogAt(size_t index, SvcEvent* out) {
  MutexLock lock(g_lock);
  const size_t kept = g_log_total < kSvcLogMax ? g_log_total : kSvcLogMax;
  if (index >= kept) {
    return false;
  }
  *out = g_log[(g_log_total - kept + index) % kSvcLogMax];
  return true;
}

SvcError SvcAdd(const char* name, const char* path, bool has_device,
                uint8_t bus, uint8_t device, uint8_t function) {
  if (!ValidName(name)) {
    return Fail("invalid service name (a-z 0-9 - _, up to 15 characters)");
  }
  if (!ValidPath(path)) {
    return Fail("invalid program path");
  }
  MutexLock lock(g_lock);
  if (Find(name) != nullptr) {
    return Fail("service already exists");
  }
  if (g_count == kSvcMaxServices) {
    return Fail("too many services", ErrorKind::kNoMemory);
  }
  Service& s = g_services[g_count++];
  memset(&s, 0, sizeof(s));
  snprintk(s.name, sizeof(s.name), "%s", name);
  snprintk(s.committed, sizeof(s.committed), "%s", path);
  s.has_device = has_device;
  s.bus = bus;
  s.device = device;
  s.function = function;
  return SaveResult();
}

SvcError SvcTrial(const char* name, const char* path, uint32_t watchdog_ms) {
  if (!ValidPath(path)) {
    return Fail("invalid program path");
  }
  if (watchdog_ms == 0 || watchdog_ms > kSvcMaxWatchdogMs) {
    return Fail("watchdog_ms must be 1..86400000");
  }
  MutexLock lock(g_lock);
  Service* s = Find(name);
  if (s == nullptr) {
    return Unknown();
  }
  if (s->state != SvcState::kStopped) {
    Reap(*s);
    Record(*s, "stop", "replaced by a new trial");
  }
  snprintk(s->trial, sizeof(s->trial), "%s", path);
  s->watchdog_ms = watchdog_ms;
  char detail[kSvcDetailMax];
  snprintk(detail, sizeof(detail), "%s watchdog %u ms", path, watchdog_ms);
  Record(*s, "trial_start", detail);
  const char* error = Spawn(*s, path, SvcState::kTrial);
  if (error != nullptr) {
    TrialFailed(*s, error);
    return Fail(error);
  }
  return Ok();
}

SvcError SvcCommit(const char* name, bool approved) {
  MutexLock lock(g_lock);
  Service* s = Find(name);
  if (s == nullptr) {
    return Unknown();
  }
  if (s->state != SvcState::kTrial) {
    return Fail("no trial is running");
  }
  char mode[16];
  const ConfigStatus status = ConfigGet(kApprovalKey, mode, sizeof(mode));
  if (status == ConfigStatus::kMissing) {
    return Fail("svc_commit_approval is not set");
  }
  if (status != ConfigStatus::kOk) {
    snprintk(g_message, sizeof(g_message), "svc_commit_approval: %s",
             ConfigStatusMessage(status));
    return Fail(g_message, ErrorKind::kIo);
  }
  const char* detail;
  if (strcmp(mode, "required") == 0) {
    if (!approved) {
      return Fail(
          "svc_commit_approval is required: a human must run 'svc commit "
          "<name> approve'");
    }
    detail = "human approved";
  } else if (strcmp(mode, "none") == 0) {
    detail = "no approval required";
  } else {
    return Fail("svc_commit_approval must be required or none");
  }
  memcpy(s->committed, s->trial, sizeof(s->committed));
  s->trial[0] = '\0';
  s->state = SvcState::kCommitted;
  Record(*s, "commit", detail);
  return SaveResult();
}

SvcError SvcStart(const char* name) {
  MutexLock lock(g_lock);
  Service* s = Find(name);
  if (s == nullptr) {
    return Unknown();
  }
  if (s->state != SvcState::kStopped) {
    return Fail("already running", ErrorKind::kBusy);
  }
  if (s->committed[0] == '\0') {
    return Fail("no committed version");
  }
  const char* error = StartCommitted(*s);
  return error == nullptr ? Ok() : Fail(error);
}

SvcError SvcStop(const char* name) {
  MutexLock lock(g_lock);
  Service* s = Find(name);
  if (s == nullptr) {
    return Unknown();
  }
  if (s->state == SvcState::kStopped) {
    return Fail("not running", ErrorKind::kBusy);
  }
  Reap(*s);
  s->trial[0] = '\0';
  Record(*s, "stop", "stopped by command");
  return Ok();
}

SvcError SvcSetEnabled(const char* name, bool enabled) {
  MutexLock lock(g_lock);
  Service* s = Find(name);
  if (s == nullptr) {
    return Unknown();
  }
  s->enabled = enabled;
  return SaveResult();
}
