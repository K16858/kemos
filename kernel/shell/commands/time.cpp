#include "drivers/rtc.hpp"
#include "shell/command.hpp"

namespace {

void PutDigits(char* dst, unsigned value, int width) {
  for (int i = width - 1; i >= 0; --i) {
    dst[i] = static_cast<char>('0' + value % 10);
    value /= 10;
  }
}

void FormatIso(uint64_t unix_seconds, char iso[21]) {
  const DateTime dt = UnixToDateTime(unix_seconds);
  PutDigits(iso, dt.year, 4);
  iso[4] = '-';
  PutDigits(iso + 5, dt.month, 2);
  iso[7] = '-';
  PutDigits(iso + 8, dt.day, 2);
  iso[10] = 'T';
  PutDigits(iso + 11, dt.hour, 2);
  iso[13] = ':';
  PutDigits(iso + 14, dt.minute, 2);
  iso[16] = ':';
  PutDigits(iso + 17, dt.second, 2);
  iso[19] = 'Z';
  iso[20] = '\0';
}

Status CmdDate(const char* /*args*/, Output& out) {
  const uint64_t unix_seconds = WallClockUnixSeconds();
  char iso[21];
  FormatIso(unix_seconds, iso);
  out.Text("%s\n", iso);
  out.Str("iso8601", iso);
  out.Uint("unix", unix_seconds);
  return Ok();
}

const Command kCommands[] = {
    {"date", "show current UTC date and time", "date", CmdDate},
};

}  // namespace

const CommandTable kTimeCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
