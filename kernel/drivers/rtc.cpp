#include "drivers/rtc.hpp"

#include "acpi/acpi.hpp"
#include "interrupt/asmfunc.h"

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
