#include "net/arp.hpp"

#include "cpu/interrupt_guard.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "task/task.hpp"

namespace {

constexpr uint16_t kEtherTypeArp = 0x0806;
constexpr uint16_t kHwEthernet = 1;
constexpr uint16_t kProtoIpv4 = 0x0800;
constexpr uint16_t kOpRequest = 1;
constexpr uint16_t kOpReply = 2;
constexpr size_t kEthHeader = 14;
constexpr size_t kArpLen = 28;
constexpr size_t kMinFrame = 60;
constexpr int kCacheSize = 8;
constexpr uint32_t kRetryTicks = 50;

struct Entry {
  bool valid;
  uint8_t ip[4];
  uint8_t mac[6];
};

Entry g_cache[kCacheSize];
int g_next_slot = 0;

bool SendArp(NetIf& netif, uint16_t op, const uint8_t dst_mac[6],
             const uint8_t target_mac[6], const uint8_t target_ip[4]) {
  uint8_t frame[kMinFrame] = {};
  NetCopy(frame, dst_mac, 6);
  NetCopy(frame + 6, netif.mac, 6);
  NetPut16(frame + 12, kEtherTypeArp);
  uint8_t* a = frame + kEthHeader;
  NetPut16(a, kHwEthernet);
  NetPut16(a + 2, kProtoIpv4);
  a[4] = 6;
  a[5] = 4;
  NetPut16(a + 6, op);
  NetCopy(a + 8, netif.mac, 6);
  NetCopy(a + 14, IpConfig().ip, 4);
  NetCopy(a + 18, target_mac, 6);
  NetCopy(a + 24, target_ip, 4);
  return NetIfSend(netif, frame, sizeof(frame));
}

void Learn(const uint8_t ip[4], const uint8_t mac[6]) {
  InterruptGuard guard;
  Entry* e = nullptr;
  for (Entry& c : g_cache) {
    if (c.valid && NetEqual(c.ip, ip, 4)) {
      e = &c;
    }
  }
  if (e == nullptr) {
    e = &g_cache[g_next_slot];
    g_next_slot = (g_next_slot + 1) % kCacheSize;
  }
  e->valid = true;
  NetCopy(e->ip, ip, 4);
  NetCopy(e->mac, mac, 6);
}

void HandleArp(NetIf& netif, const uint8_t* a) {
  if (NetGet16(a) != kHwEthernet || NetGet16(a + 2) != kProtoIpv4 || a[4] != 6 ||
      a[5] != 4) {
    return;
  }
  const uint16_t op = NetGet16(a + 6);
  const uint8_t* sender_mac = a + 8;
  const uint8_t* sender_ip = a + 14;
  const uint8_t* target_ip = a + 24;
  if (!NetEqual(target_ip, IpConfig().ip, 4)) {
    return;
  }
  if (op == kOpReply) {
    Learn(sender_ip, sender_mac);
  } else if (op == kOpRequest) {
    Learn(sender_ip, sender_mac);
    SendArp(netif, kOpReply, sender_mac, sender_mac, sender_ip);
  }
}

}  // namespace

void ArpReceive(NetIf& netif, const uint8_t* payload, size_t len) {
  if (len >= kArpLen) {
    HandleArp(netif, payload);
  }
}

bool ArpRequest(NetIf& netif, const uint8_t ip[4]) {
  static const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  static const uint8_t kZero[6] = {};
  return SendArp(netif, kOpRequest, kBroadcast, kZero, ip);
}

bool ArpLookup(const uint8_t ip[4], uint8_t mac[6]) {
  InterruptGuard guard;
  for (const Entry& c : g_cache) {
    if (c.valid && NetEqual(c.ip, ip, 4)) {
      NetCopy(mac, c.mac, 6);
      return true;
    }
  }
  return false;
}

bool ArpResolve(NetIf& netif, const uint8_t ip[4], uint8_t mac[6],
                uint32_t timeout_ms) {
  const uint64_t ticks = (static_cast<uint64_t>(timeout_ms) + 9) / 10;
  for (uint64_t waited = 0; waited < ticks; ++waited) {
    if (ArpLookup(ip, mac)) {
      return true;
    }
    if (waited % kRetryTicks == 0) {
      ArpRequest(netif, ip);
    }
    SleepTicks(1);
  }
  return ArpLookup(ip, mac);
}
