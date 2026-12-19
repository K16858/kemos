#include "net/dns.hpp"

#include "cpu/interrupt_guard.hpp"
#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "net/udp.hpp"

namespace {

constexpr uint16_t kDnsPort = 53;
constexpr size_t kHeaderLen = 12;
constexpr size_t kNameMax = 255;
constexpr uint16_t kTypeA = 1;
constexpr uint16_t kTypeCname = 5;
constexpr uint16_t kClassIn = 1;
constexpr uint32_t kWaitMs = 2000;
constexpr int kAttempts = 3;
constexpr int kMaxCnameDepth = 8;
constexpr int kMaxPointerJumps = 16;
constexpr int kCacheSize = 8;
constexpr uint32_t kMaxTtl = 3600;

struct CacheEntry {
  bool valid;
  char name[kNameMax + 1];
  uint8_t ip[4];
  uint64_t expires;
};

CacheEntry g_cache[kCacheSize];
int g_next_slot = 0;
uint16_t g_next_id = 0x4b00;

char Lower(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

bool NameEq(const char* a, const char* b) {
  while (*a != '\0' && Lower(*a) == Lower(*b)) {
    ++a;
    ++b;
  }
  return *a == *b;
}

size_t StrLen(const char* s) {
  size_t n = 0;
  while (s[n] != '\0') {
    ++n;
  }
  return n;
}

bool ValidName(const char* name) {
  const size_t len = StrLen(name);
  if (len == 0 || len > 253) {
    return false;
  }
  size_t label = 0;
  for (size_t i = 0; i < len; ++i) {
    if (name[i] == '.') {
      if (label == 0) {
        return false;
      }
      label = 0;
    } else if (++label > 63) {
      return false;
    }
  }
  return label != 0;
}

size_t BuildQuery(uint8_t* p, uint16_t id, const char* name) {
  NetPut16(p, id);
  NetPut16(p + 2, 0x0100);
  NetPut16(p + 4, 1);
  NetPut16(p + 6, 0);
  NetPut16(p + 8, 0);
  NetPut16(p + 10, 0);
  size_t n = kHeaderLen;
  size_t label_at = n++;
  uint8_t label_len = 0;
  for (const char* c = name;; ++c) {
    if (*c == '.' || *c == '\0') {
      p[label_at] = label_len;
      if (*c == '\0') {
        break;
      }
      label_at = n++;
      label_len = 0;
    } else {
      p[n++] = static_cast<uint8_t>(*c);
      ++label_len;
    }
  }
  p[n++] = 0;
  NetPut16(p + n, kTypeA);
  NetPut16(p + n + 2, kClassIn);
  return n + 4;
}

// Decodes the (possibly compressed) name at `pos` as dotted text. `next` gets
// the offset just after the name's first encoding.
bool DecodeName(const uint8_t* msg, size_t len, size_t pos, char* out,
                size_t* next) {
  size_t o = 0;
  int jumps = 0;
  bool jumped = false;
  for (;;) {
    if (pos >= len) {
      return false;
    }
    const uint8_t c = msg[pos];
    if ((c & 0xc0) == 0xc0) {
      if (pos + 1 >= len || ++jumps > kMaxPointerJumps) {
        return false;
      }
      if (!jumped) {
        *next = pos + 2;
        jumped = true;
      }
      pos = static_cast<size_t>(c & 0x3f) << 8 | msg[pos + 1];
    } else if ((c & 0xc0) != 0) {
      return false;
    } else if (c == 0) {
      if (!jumped) {
        *next = pos + 1;
      }
      out[o] = '\0';
      return true;
    } else {
      if (pos + 1 + c > len || o + c + 1 >= kNameMax) {
        return false;
      }
      if (o > 0) {
        out[o++] = '.';
      }
      for (size_t i = 0; i < c; ++i) {
        out[o++] = static_cast<char>(msg[pos + 1 + i]);
      }
      pos += 1 + c;
    }
  }
}

struct Answer {
  char owner[kNameMax + 1];
  uint16_t type;
  uint32_t ttl;
  size_t rdata;
  size_t rdlen;
};

// Walks the answer section; returns false on a malformed message.
template <typename F>
bool ForEachAnswer(const uint8_t* msg, size_t len, size_t pos, int count,
                   F&& fn) {
  for (int i = 0; i < count; ++i) {
    Answer a;
    if (!DecodeName(msg, len, pos, a.owner, &pos) || pos + 10 > len) {
      return false;
    }
    a.type = NetGet16(msg + pos);
    a.ttl = NetGet32(msg + pos + 4);
    a.rdlen = NetGet16(msg + pos + 8);
    a.rdata = pos + 10;
    if (a.rdata + a.rdlen > len) {
      return false;
    }
    fn(a);
    pos = a.rdata + a.rdlen;
  }
  return true;
}

// Returns nullptr and fills ip/ttl on success.
const char* ParseResponse(const uint8_t* msg, size_t len, uint16_t id,
                          const char* name, uint8_t ip[4], uint32_t* ttl) {
  if (len < kHeaderLen || NetGet16(msg) != id || (msg[2] & 0x80) == 0) {
    return "bad response";
  }
  const unsigned rcode = msg[3] & 0xf;
  if (rcode == 3) {
    return "name not found";
  }
  if (rcode != 0) {
    return "server error";
  }
  if (NetGet16(msg + 4) != 1) {
    return "bad response";
  }
  size_t pos = kHeaderLen;
  char qname[kNameMax + 1];
  if (!DecodeName(msg, len, pos, qname, &pos) || pos + 4 > len) {
    return "bad response";
  }
  pos += 4;
  const int answers = NetGet16(msg + 6);

  char target[kNameMax + 1];
  size_t n = 0;
  for (; name[n] != '\0'; ++n) {
    target[n] = name[n];
  }
  target[n] = '\0';

  for (int depth = 0; depth <= kMaxCnameDepth; ++depth) {
    bool found = false;
    bool moved = false;
    char next_target[kNameMax + 1];
    const bool ok = ForEachAnswer(msg, len, pos, answers, [&](const Answer& a) {
      if (found || moved || !NameEq(a.owner, target)) {
        return;
      }
      if (a.type == kTypeA && a.rdlen == 4) {
        NetCopy(ip, msg + a.rdata, 4);
        *ttl = a.ttl;
        found = true;
      } else if (a.type == kTypeCname) {
        size_t unused;
        moved = DecodeName(msg, len, a.rdata, next_target, &unused);
      }
    });
    if (!ok) {
      return "bad response";
    }
    if (found) {
      return nullptr;
    }
    if (!moved) {
      return "no A record";
    }
    size_t i = 0;
    for (; next_target[i] != '\0'; ++i) {
      target[i] = next_target[i];
    }
    target[i] = '\0';
  }
  return "CNAME chain too long";
}

bool CacheLookup(const char* name, DnsResult& result) {
  InterruptGuard guard;
  const uint64_t now = TimerGetTicks();
  for (CacheEntry& e : g_cache) {
    if (!e.valid || !NameEq(e.name, name)) {
      continue;
    }
    if (now >= e.expires) {
      e.valid = false;
      return false;
    }
    NetCopy(result.ip, e.ip, 4);
    result.ttl = static_cast<uint32_t>((e.expires - now) / TimerFrequency());
    result.cached = true;
    return true;
  }
  return false;
}

void CacheStore(const char* name, const uint8_t ip[4], uint32_t ttl) {
  if (ttl == 0) {
    return;
  }
  InterruptGuard guard;
  CacheEntry* slot = nullptr;
  for (CacheEntry& e : g_cache) {
    if (e.valid && NameEq(e.name, name)) {
      slot = &e;
    }
  }
  if (slot == nullptr) {
    slot = &g_cache[g_next_slot];
    g_next_slot = (g_next_slot + 1) % kCacheSize;
  }
  size_t i = 0;
  for (; name[i] != '\0'; ++i) {
    slot->name[i] = name[i];
  }
  slot->name[i] = '\0';
  NetCopy(slot->ip, ip, 4);
  slot->expires = TimerGetTicks() +
                  static_cast<uint64_t>(ttl < kMaxTtl ? ttl : kMaxTtl) *
                      TimerFrequency();
  slot->valid = true;
}

}  // namespace

const char* DnsResolve(const char* name, DnsResult& result) {
  if (!ValidName(name)) {
    return "invalid name";
  }
  if (CacheLookup(name, result)) {
    return nullptr;
  }
  const Ipv4Config config = IpConfig();
  if ((config.dns[0] | config.dns[1] | config.dns[2] | config.dns[3]) == 0) {
    return "no DNS server";
  }
  UdpSocket* socket = UdpOpen(0);
  if (socket == nullptr) {
    return "no free socket";
  }
  uint16_t id;
  {
    InterruptGuard guard;
    id = g_next_id++;
  }
  uint8_t query[kHeaderLen + kNameMax + 8];
  const size_t query_len = BuildQuery(query, id, name);

  const char* err = "no response";
  for (int attempt = 0; attempt < kAttempts; ++attempt) {
    if (!UdpSendTo(socket, config.dns, kDnsPort, query, query_len)) {
      err = "send failed";
      break;
    }
    uint8_t buf[kUdpMaxPayload];
    uint8_t src[4];
    uint16_t src_port;
    const int n = UdpRecvFrom(socket, buf, sizeof(buf), src, &src_port,
                              kWaitMs);
    if (n < 0) {
      continue;
    }
    err = ParseResponse(buf, static_cast<size_t>(n), id, name, result.ip,
                        &result.ttl);
    break;
  }
  UdpClose(socket);
  if (err == nullptr) {
    result.cached = false;
    CacheStore(name, result.ip, result.ttl);
  }
  return err;
}
