#pragma once

#include <cstdint>

struct SntpResult {
  uint8_t server[4];
  uint64_t unix_seconds;
};

// Task context only. Sends one SNTPv4 request (UDP/123) to the NTP server from
// DHCP option 42, or to pool.ntp.org when DHCP offered none, and returns the
// server's transmit time. No retry and no round-trip compensation: accuracy is
// about a second. Returns nullptr on success, otherwise a static error message.
const char* SntpQuery(SntpResult& result);
