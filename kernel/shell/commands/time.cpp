#include "drivers/rtc.hpp"
#include "lib/timezone.hpp"
#include "net/bytes.hpp"
#include "net/sntp.hpp"
#include "shell/command.hpp"

namespace {

Status CmdDate(const char* /*args*/, Output& out) {
  const TimeZone zone = LoadTimeZone();
  if (zone.kind == TimeZoneKind::kInvalid) {
    return Failure("timezone in /etc/kemos.conf is invalid (expected +HH:MM)");
  }
  char label[8];
  TimeZoneLabel(zone, label, sizeof(label));
  out.Time("time", WallClockUnixSeconds());
  out.Str("timezone", label);
  out.Bool("synced", WallClockSynced());
  return Ok();
}

Status CmdNtp(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  SntpResult result;
  const char* err = SntpQuery(result);
  if (err != nullptr) {
    return Failure(err);
  }
  const int64_t offset = static_cast<int64_t>(result.unix_seconds) -
                         static_cast<int64_t>(WallClockUnixSeconds());
  SetWallClock(result.unix_seconds);
  char server[16];
  FormatIp(result.server, server);
  out.Str("server", server);
  out.Time("time", result.unix_seconds);
  out.Uint("offset_abs", static_cast<uint64_t>(offset < 0 ? -offset : offset));
  out.Bool("offset_negative", offset < 0);
  return Ok();
}

const Command kCommands[] = {
    {"date", "show current date and time", "date", CmdDate},
    {"ntp", "set the clock from an NTP server (DHCP option 42 or pool.ntp.org)",
     "ntp", CmdNtp},
};

}  // namespace

const CommandTable kTimeCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
