#pragma once

#include <cstddef>
#include <cstdint>

#include "fs/vfs.hpp"
#include "shell/output.hpp"

constexpr size_t kSvcNameMax = 16;
constexpr size_t kSvcResultMax = 96;
constexpr size_t kSvcEventMax = 16;
constexpr size_t kSvcDetailMax = 96;
constexpr size_t kSvcMaxServices = 8;
constexpr size_t kSvcLogMax = 32;
constexpr uint32_t kSvcMaxWatchdogMs = 86400000;

enum class SvcState { kStopped, kCommitted, kTrial };

struct SvcInfo {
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

struct SvcEvent {
  uint64_t uptime_ms;
  uint64_t unix_seconds;  // 0 if the clock was not set
  char name[kSvcNameMax];
  char event[kSvcEventMax];
  char detail[kSvcDetailMax];
};

// message == nullptr means success.
struct SvcError {
  const char* message;
  ErrorKind kind;
};

// After the VFS is mounted: loads /svc/services.txt, starts the enabled
// committed versions and starts the watchdog task.
void SvcInit();

bool SvcGet(const char* name, SvcInfo* out);
bool SvcGetAt(size_t index, SvcInfo* out);
// Oldest first. Holds the events since boot (the file /svc/log.txt keeps all).
bool SvcLogAt(size_t index, SvcEvent* out);

SvcError SvcAdd(const char* name, const char* path, bool has_device,
                uint8_t bus, uint8_t device, uint8_t function);
// Stops the running version, runs `path` as the trial with a heartbeat
// watchdog. A failing trial reverts to the committed version.
SvcError SvcTrial(const char* name, const char* path, uint32_t watchdog_ms);
// Promotes the running trial. Needs svc_commit_approval in /etc/kemos.conf.
SvcError SvcCommit(const char* name, bool approved);
SvcError SvcStart(const char* name);
SvcError SvcStop(const char* name);
SvcError SvcSetEnabled(const char* name, bool enabled);
