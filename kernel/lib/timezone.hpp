#pragma once

#include <cstddef>
#include <cstdint>

// /etc/kemos.conf key `timezone`: a fixed offset such as +09:00. A missing key
// means UTC, which is written with a "Z" suffix.
enum class TimeZoneKind { kUtc, kOffset, kInvalid };

struct TimeZone {
  TimeZoneKind kind;
  int32_t offset_seconds;
};

// Task context only.
TimeZone LoadTimeZone();

// "Z", "+09:00" or "UTC (invalid timezone)".
void TimeZoneLabel(const TimeZone& zone, char* buf, size_t cap);

// "2026-12-20 19:04:05 +09:00".
void FormatLocalTime(uint64_t unix_seconds, const TimeZone& zone, char* buf,
                     size_t cap);
