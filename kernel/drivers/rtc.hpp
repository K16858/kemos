#pragma once

#include <cstdint>

struct DateTime {
  uint16_t year;
  uint8_t month;
  uint8_t day;
  uint8_t hour;
  uint8_t minute;
  uint8_t second;
};

DateTime ReadRtc();

uint64_t DateTimeToUnix(const DateTime& dt);
DateTime UnixToDateTime(uint64_t unix_seconds);

void InitializeWallClock();
uint64_t WallClockUnixSeconds();
