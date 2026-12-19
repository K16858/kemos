#include "drivers/rtc.hpp"

#include "acpi/acpi.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/timer.hpp"

namespace {

constexpr uint16_t kCmosIndexPort = 0x70;
constexpr uint16_t kCmosDataPort = 0x71;

constexpr uint8_t kRegSeconds = 0x00;
constexpr uint8_t kRegMinutes = 0x02;
constexpr uint8_t kRegHours = 0x04;
constexpr uint8_t kRegDay = 0x07;
constexpr uint8_t kRegMonth = 0x08;
constexpr uint8_t kRegYear = 0x09;
constexpr uint8_t kRegStatusA = 0x0a;
constexpr uint8_t kRegStatusB = 0x0b;

constexpr uint8_t kStatusAUpdateInProgress = 0x80;
constexpr uint8_t kStatusB24Hour = 0x02;
constexpr uint8_t kStatusBBinary = 0x04;
constexpr uint8_t kHourPmFlag = 0x80;

// ACPI: a FADT century field of 0 means the platform has no century register.
// The century is then taken to be 20xx.
constexpr uint8_t kDefaultCentury = 20;

struct RawTime {
  uint8_t second, minute, hour, day, month, year, century;

  bool operator==(const RawTime& o) const {
    return second == o.second && minute == o.minute && hour == o.hour &&
           day == o.day && month == o.month && year == o.year &&
           century == o.century;
  }
};

uint8_t ReadCmos(uint8_t reg) {
  IoOut8(kCmosIndexPort, reg);
  return IoIn8(kCmosDataPort);
}

RawTime ReadRaw(uint8_t century_reg) {
  while (ReadCmos(kRegStatusA) & kStatusAUpdateInProgress) {
  }
  RawTime t;
  t.second = ReadCmos(kRegSeconds);
  t.minute = ReadCmos(kRegMinutes);
  t.hour = ReadCmos(kRegHours);
  t.day = ReadCmos(kRegDay);
  t.month = ReadCmos(kRegMonth);
  t.year = ReadCmos(kRegYear);
  t.century = century_reg != 0 ? ReadCmos(century_reg) : 0;
  return t;
}

uint8_t FromBcd(uint8_t v) {
  return (v >> 4) * 10 + (v & 0x0f);
}

}  // namespace

DateTime ReadRtc() {
  const FadtInfo& fadt = GetFadt();
  const uint8_t century_reg = fadt.valid ? fadt.century_register : 0;

  RawTime prev = ReadRaw(century_reg);
  RawTime cur = ReadRaw(century_reg);
  while (!(prev == cur)) {
    prev = cur;
    cur = ReadRaw(century_reg);
  }

  const uint8_t status_b = ReadCmos(kRegStatusB);
  const bool pm = !(status_b & kStatusB24Hour) && (cur.hour & kHourPmFlag);
  cur.hour &= ~kHourPmFlag;
  if (!(status_b & kStatusBBinary)) {
    cur.second = FromBcd(cur.second);
    cur.minute = FromBcd(cur.minute);
    cur.hour = FromBcd(cur.hour);
    cur.day = FromBcd(cur.day);
    cur.month = FromBcd(cur.month);
    cur.year = FromBcd(cur.year);
    cur.century = FromBcd(cur.century);
  }
  if (!(status_b & kStatusB24Hour)) {
    cur.hour = (cur.hour % 12) + (pm ? 12 : 0);
  }
  const uint8_t century = century_reg != 0 ? cur.century : kDefaultCentury;

  return {static_cast<uint16_t>(century * 100 + cur.year), cur.month, cur.day,
          cur.hour, cur.minute, cur.second};
}

namespace {

constexpr uint64_t kSecondsPerDay = 86400;

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// days_from_civil).
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

}  // namespace

uint64_t DateTimeToUnix(const DateTime& dt) {
  const int64_t days = DaysFromCivil(dt.year, dt.month, dt.day);
  return static_cast<uint64_t>(days) * kSecondsPerDay + dt.hour * 3600u +
         dt.minute * 60u + dt.second;
}

DateTime UnixToDateTime(uint64_t unix_seconds) {
  const int64_t z =
      static_cast<int64_t>(unix_seconds / kSecondsPerDay) + 719468;
  const uint32_t secs = static_cast<uint32_t>(unix_seconds % kSecondsPerDay);
  const int64_t era = z / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned day = doy - (153 * mp + 2) / 5 + 1;
  const unsigned month = mp < 10 ? mp + 3 : mp - 9;
  const int64_t year = static_cast<int64_t>(yoe) + era * 400 + (month <= 2);
  return {static_cast<uint16_t>(year), static_cast<uint8_t>(month),
          static_cast<uint8_t>(day), static_cast<uint8_t>(secs / 3600),
          static_cast<uint8_t>(secs % 3600 / 60),
          static_cast<uint8_t>(secs % 60)};
}

namespace {

uint64_t g_boot_unix = 0;
uint64_t g_boot_ticks = 0;
bool g_synced = false;

}  // namespace

void InitializeWallClock() {
  g_boot_unix = DateTimeToUnix(ReadRtc());
  g_boot_ticks = TimerGetTicks();
}

uint64_t WallClockUnixSeconds() {
  return g_boot_unix + (TimerGetTicks() - g_boot_ticks) / TimerFrequency();
}

void SetWallClock(uint64_t unix_seconds) {
  g_boot_unix = unix_seconds - (TimerGetTicks() - g_boot_ticks) / TimerFrequency();
  g_synced = true;
}

bool WallClockSynced() { return g_synced; }
