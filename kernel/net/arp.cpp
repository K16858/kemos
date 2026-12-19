#include "net/arp.hpp"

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

struct Entry {
  bool valid;
  uint8_t ip[4];
  uint8_t mac[6];
};

Entry g_cache[kCacheSize];
int g_next_slot = 0;

void Put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

uint16_t Get16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] << 8 | p[1]);
}

void Copy(uint8_t* dst, const uint8_t* src, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    dst[i] = src[i];
  }
}

bool Equal(const uint8_t* a, const uint8_t* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

bool SendArp(NetIf& netif, uint16_t op, const uint8_t dst_mac[6],
             const uint8_t target_mac[6], const uint8_t target_ip[4]) {
  uint8_t frame[kMinFrame] = {};
  Copy(frame, dst_mac, 6);
  Copy(frame + 6, netif.mac, 6);
  Put16(frame + 12, kEtherTypeArp);
  uint8_t* a = frame + kEthHeader;
  Put16(a, kHwEthernet);
  Put16(a + 2, kProtoIpv4);
  a[4] = 6;
  a[5] = 4;
  Put16(a + 6, op);
  Copy(a + 8, netif.mac, 6);
  Copy(a + 14, kLocalIp, 4);
  Copy(a + 18, target_mac, 6);
  Copy(a + 24, target_ip, 4);
  return NetIfSend(netif, frame, sizeof(frame));
}

void Learn(const uint8_t ip[4], const uint8_t mac[6]) {
  Entry* e = nullptr;
  for (Entry& c : g_cache) {
    if (c.valid && Equal(c.ip, ip, 4)) {
      e = &c;
    }
  }
  if (e == nullptr) {
    e = &g_cache[g_next_slot];
    g_next_slot = (g_next_slot + 1) % kCacheSize;
  }
  e->valid = true;
  Copy(e->ip, ip, 4);
  Copy(e->mac, mac, 6);
}

void HandleArp(NetIf& netif, const uint8_t* a) {
  if (Get16(a) != kHwEthernet || Get16(a + 2) != kProtoIpv4 || a[4] != 6 ||
      a[5] != 4) {
    return;
  }
  const uint16_t op = Get16(a + 6);
  const uint8_t* sender_mac = a + 8;
  const uint8_t* sender_ip = a + 14;
  const uint8_t* target_ip = a + 24;
  if (!Equal(target_ip, kLocalIp, 4)) {
    return;
  }
  if (op == kOpReply) {
    Learn(sender_ip, sender_mac);
  } else if (op == kOpRequest) {
    Learn(sender_ip, sender_mac);
    SendArp(netif, kOpReply, sender_mac, sender_mac, sender_ip);
  }
}

void OnFrame(NetIf& netif, const uint8_t* frame, size_t len) {
  if (len < kEthHeader + kArpLen || Get16(frame + 12) != kEtherTypeArp) {
    return;
  }
  HandleArp(netif, frame + kEthHeader);
}

}  // namespace

void InitializeNet() { NetIfSetRxHandler(OnFrame); }

bool ArpRequest(NetIf& netif, const uint8_t ip[4]) {
  static const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  static const uint8_t kZero[6] = {};
  return SendArp(netif, kOpRequest, kBroadcast, kZero, ip);
}

bool ArpLookup(const uint8_t ip[4], uint8_t mac[6]) {
  for (const Entry& c : g_cache) {
    if (c.valid && Equal(c.ip, ip, 4)) {
      Copy(mac, c.mac, 6);
      return true;
    }
  }
  return false;
}
