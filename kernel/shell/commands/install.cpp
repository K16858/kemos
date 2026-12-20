#include <cstring>

#include "block/block.hpp"
#include "install/install.hpp"
#include "install/setup.hpp"
#include "shell/machine.hpp"
#include "shell/command.hpp"

namespace {

const char* NextToken(const char* s, char* buf, size_t size) {
  while (*s == ' ') {
    ++s;
  }
  size_t n = 0;
  while (*s != '\0' && *s != ' ') {
    if (n + 1 < size) {
      buf[n++] = *s;
    }
    ++s;
  }
  buf[n] = '\0';
  return s;
}

Status CmdInstall(const char* args, Output& out) {
  char disk_name[16];
  char token[16];
  char extra[2];
  args = NextToken(args, disk_name, sizeof(disk_name));
  args = NextToken(args, token, sizeof(token));
  NextToken(args, extra, sizeof(extra));
  if (disk_name[0] == '\0' || strcmp(disk_name, token) != 0 ||
      extra[0] != '\0') {
    return UsageError();
  }
  BlockDevice* disk = FindBlockDevice(disk_name);
  if (disk == nullptr) {
    return Failure("no such disk", ErrorKind::kNoDevice);
  }
  InstallReport report;
  ErrorKind kind;
  const char* error = Install(disk, nullptr, &report, &kind);
  if (error != nullptr) {
    return Failure(error, kind);
  }
  out.Str("disk", disk->name);
  out.Str("partition", report.partition);
  out.Uint("esp_lba", report.esp_first_lba);
  out.Uint("esp_sectors", report.esp_sectors);
  out.Str("data_partition", report.data_partition);
  out.Uint("data_lba", report.data_first_lba);
  out.Uint("data_sectors", report.data_sectors);
  out.Uint("files", report.files);
  out.Uint("bytes", report.bytes);
  out.Bool("verified", true);
  out.Bool("mounted_root", report.mounted_root);
  return Ok();
}

Status CmdSetup(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  if (MachineActive()) {
    return Failure("setup is interactive: run `mode human` first",
                   ErrorKind::kRefused);
  }
  SetupResult result;
  ErrorKind kind;
  const char* error = RunSetup(&result, &kind);
  if (error != nullptr) {
    return Failure(error, kind);
  }
  out.Str("disk", result.disk->name);
  out.Str("partition", result.report.partition);
  out.Str("data_partition", result.report.data_partition);
  out.Uint("files", result.report.files);
  out.Bool("verified", true);
  return Ok();
}

Status CmdUpgrade(const char* args, Output& out) {
  char disk_name[16];
  char extra[2];
  args = NextToken(args, disk_name, sizeof(disk_name));
  NextToken(args, extra, sizeof(extra));
  if (disk_name[0] == '\0' || extra[0] != '\0') {
    return UsageError();
  }
  BlockDevice* disk = FindBlockDevice(disk_name);
  if (disk == nullptr) {
    return Failure("no such disk", ErrorKind::kNoDevice);
  }
  InstallReport report;
  ErrorKind kind;
  const char* error = Upgrade(disk, &report, &kind);
  if (error != nullptr) {
    return Failure(error, kind);
  }
  out.Str("disk", disk->name);
  out.Str("partition", report.partition);
  out.Uint("files", report.files);
  out.Uint("bytes", report.bytes);
  out.Bool("verified", true);
  return Ok();
}

const Command kCommands[] = {
    {"install", "wipe a disk and install KEMOS (token = disk name)",
     "install DISK DISK", CmdInstall},
    {"setup", "interactive installer (keyboard, disk, time zone, AI agent)",
     "setup", CmdSetup},
    {"upgrade", "replace the system files of an installed disk (keeps config and data)",
     "upgrade DISK", CmdUpgrade},
};

}  // namespace

const CommandTable kInstallCommands = {
    kCommands, sizeof(kCommands) / sizeof(kCommands[0])};
