#include "lib/timezone.hpp"

#include "drivers/rtc.hpp"
#include "lib/config.hpp"
#include "shell/printk.hpp"

namespace {

constexpr int kMaxOffsetHours = 14;
constexpr int kSecondsPerHour = 3600;
constexpr int kSecondsPerMinute = 60;

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

int Digits2(const char* s) { return (s[0] - '0') * 10 + (s[1] - '0'); }

bool ParseOffset(const char* text, int32_t* seconds) {
  if ((text[0] != '+' && text[0] != '-') || !IsDigit(text[1]) ||
      !IsDigit(text[2]) || text[3] != ':' || !IsDigit(text[4]) ||
      !IsDigit(text[5]) || text[6] != '\0') {
    return false;
  }
  const int hours = Digits2(text + 1);
  const int minutes = Digits2(text + 4);
  if (hours > kMaxOffsetHours || minutes >= 60) {
    return false;
  }
  const int value = hours * kSecondsPerHour + minutes * kSecondsPerMinute;
  *seconds = text[0] == '-' ? -value : value;
  return true;
}

}  // namespace

TimeZone LoadTimeZone() {
  char value[16];
  const ConfigStatus status = ConfigGet("timezone", value, sizeof(value));
  if (status == ConfigStatus::kMissing || status == ConfigStatus::kNoFile) {
    return {TimeZoneKind::kUtc, 0};
  }
  int32_t seconds = 0;
  if (status != ConfigStatus::kOk || !ParseOffset(value, &seconds)) {
    return {TimeZoneKind::kInvalid, 0};
  }
  return {TimeZoneKind::kOffset, seconds};
}

void TimeZoneLabel(const TimeZone& zone, char* buf, size_t cap) {
  switch (zone.kind) {
    case TimeZoneKind::kUtc:
      snprintk(buf, cap, "Z");
      break;
    case TimeZoneKind::kInvalid:
      snprintk(buf, cap, "UTC (invalid timezone)");
      break;
    case TimeZoneKind::kOffset: {
      const int32_t magnitude =
          zone.offset_seconds < 0 ? -zone.offset_seconds : zone.offset_seconds;
      snprintk(buf, cap, "%c%02d:%02d", zone.offset_seconds < 0 ? '-' : '+',
               static_cast<int>(magnitude / kSecondsPerHour),
               static_cast<int>(magnitude % kSecondsPerHour / kSecondsPerMinute));
      break;
    }
  }
}

void FormatLocalTime(uint64_t unix_seconds, const TimeZone& zone, char* buf,
                     size_t cap) {
  const DateTime dt = UnixToDateTime(unix_seconds + zone.offset_seconds);
  char label[32];
  TimeZoneLabel(zone, label, sizeof(label));
  snprintk(buf, cap, "%04u-%02u-%02u %02u:%02u:%02u %s",
           static_cast<unsigned>(dt.year), static_cast<unsigned>(dt.month),
           static_cast<unsigned>(dt.day), static_cast<unsigned>(dt.hour),
           static_cast<unsigned>(dt.minute), static_cast<unsigned>(dt.second),
           label);
}
