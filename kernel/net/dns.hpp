#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t kDnsNameMax = 255;

struct DnsResult {
  uint8_t ip[4];
  uint32_t ttl;  // seconds left (remaining for cached answers)
  bool cached;
};

// Task context only. Resolves an A record through the DNS server from the
// IPv4 configuration: follows CNAME chains in the answer section, takes the
// first A record and caches it for its TTL (8 entries). Returns nullptr on
// success, otherwise a static error message.
const char* DnsResolve(const char* name, DnsResult& result);
