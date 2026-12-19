#include "net/ip.hpp"

#include "cpu/interrupt_guard.hpp"
#include "net/arp.hpp"
#include "net/bytes.hpp"

namespace {

constexpr uint16_t kEtherTypeIpv4 = 0x0800;
constexpr size_t kEthHeader = 14;
constexpr uint16_t kFlagDf = 0x4000;
constexpr uint16_t kFlagMf = 0x2000;
constexpr uint16_t kFragOffsetMask = 0x1fff;
constexpr uint8_t kDefaultTtl = 64;
constexpr int kMaxProtocols = 4;
constexpr uint32_t kArpTimeoutMs = 2000;

struct Protocol {
  uint8_t number;
  IpProtocolHandler handler;
};

Ipv4Config g_config = {{10, 0, 2, 15}, {255, 255, 255, 0}, {10, 0, 2, 2},
                       {10, 0, 2, 3}, 0};
IpStats g_stats;
Protocol g_protocols[kMaxProtocols];
int g_protocol_count = 0;
uint16_t g_next_id = 1;

const uint8_t kLimitedBroadcast[4] = {255, 255, 255, 255};
const uint8_t kEthBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

bool IsZero(const uint8_t ip[4]) {
  return (ip[0] | ip[1] | ip[2] | ip[3]) == 0;
}

bool IsOnLink(const Ipv4Config& c, const uint8_t ip[4]) {
  for (int i = 0; i < 4; ++i) {
    if ((ip[i] & c.mask[i]) != (c.ip[i] & c.mask[i])) {
      return false;
    }
  }
  return true;
}

bool IsDirectedBroadcast(const Ipv4Config& c, const uint8_t ip[4]) {
  if (IsZero(c.mask) || !IsOnLink(c, ip)) {
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    if ((ip[i] | c.mask[i]) != 0xff) {
      return false;
    }
  }
  return true;
}

bool ForUs(const Ipv4Config& c, const uint8_t dst[4]) {
  return IsZero(c.ip) || NetEqual(dst, c.ip, 4) ||
         NetEqual(dst, kLimitedBroadcast, 4) || IsDirectedBroadcast(c, dst);
}

bool Transmit(uint8_t protocol, const uint8_t dst[4], const uint8_t* payload,
              size_t len, bool may_block) {
  if (len > kIpMaxPayload || NetIfCount() == 0) {
    return false;
  }
  NetIf& netif = NetIfAt(0);
  const Ipv4Config c = IpConfig();

  uint8_t next_hop_mac[6];
  if (NetEqual(dst, kLimitedBroadcast, 4) || IsDirectedBroadcast(c, dst)) {
    NetCopy(next_hop_mac, kEthBroadcast, 6);
  } else {
    const uint8_t* hop = IsOnLink(c, dst) ? dst : c.gateway;
    if (IsZero(hop)) {
      ++g_stats.tx_no_route;
      return false;
    }
    const bool found = may_block ? ArpResolve(netif, hop, next_hop_mac,
                                              kArpTimeoutMs)
                                 : ArpLookup(hop, next_hop_mac);
    if (!found) {
      ++g_stats.tx_arp_failed;
      return false;
    }
  }

  uint8_t frame[kEthMaxFrame];
  NetCopy(frame, next_hop_mac, 6);
  NetCopy(frame + 6, netif.mac, 6);
  NetPut16(frame + 12, kEtherTypeIpv4);
  uint8_t* h = frame + kEthHeader;
  h[0] = 0x45;
  h[1] = 0;
  NetPut16(h + 2, static_cast<uint16_t>(kIpHeaderLen + len));
  {
    InterruptGuard guard;
    NetPut16(h + 4, g_next_id++);
  }
  NetPut16(h + 6, kFlagDf);
  h[8] = kDefaultTtl;
  h[9] = protocol;
  NetPut16(h + 10, 0);
  NetCopy(h + 12, c.ip, 4);
  NetCopy(h + 16, dst, 4);
  NetPut16(h + 10, NetChecksumFinish(NetChecksumAdd(0, h, kIpHeaderLen)));
  NetCopy(h + kIpHeaderLen, payload, len);

  size_t total = kEthHeader + kIpHeaderLen + len;
  if (total < 60) {
    for (size_t i = total; i < 60; ++i) {
      frame[i] = 0;
    }
    total = 60;
  }
  if (!NetIfSend(netif, frame, total)) {
    return false;
  }
  ++g_stats.tx_packets;
  return true;
}

}  // namespace

uint32_t NetChecksumAdd(uint32_t sum, const uint8_t* data, size_t len) {
  for (size_t i = 0; i + 1 < len; i += 2) {
    sum += NetGet16(data + i);
  }
  if (len & 1) {
    sum += static_cast<uint32_t>(data[len - 1]) << 8;
  }
  return sum;
}

uint16_t NetChecksumFinish(uint32_t sum) {
  while (sum >> 16) {
    sum = (sum & 0xffff) + (sum >> 16);
  }
  return static_cast<uint16_t>(~sum);
}

bool IpRegisterProtocol(uint8_t protocol, IpProtocolHandler handler) {
  if (g_protocol_count >= kMaxProtocols) {
    return false;
  }
  g_protocols[g_protocol_count++] = {protocol, handler};
  return true;
}

Ipv4Config IpConfig() {
  InterruptGuard guard;
  return g_config;
}

void IpSetConfig(const Ipv4Config& config) {
  InterruptGuard guard;
  g_config = config;
}

IpStats IpGetStats() {
  InterruptGuard guard;
  return g_stats;
}

void IpReceive(NetIf& netif, const uint8_t* p, size_t len) {
  if (len < kIpHeaderLen || (p[0] >> 4) != 4) {
    ++g_stats.rx_bad;
    return;
  }
  const size_t ihl = static_cast<size_t>(p[0] & 0xf) * 4;
  const size_t total = NetGet16(p + 2);
  if (ihl < kIpHeaderLen || total < ihl || total > len ||
      NetChecksumFinish(NetChecksumAdd(0, p, ihl)) != 0) {
    ++g_stats.rx_bad;
    return;
  }
  const uint16_t frag = NetGet16(p + 6);
  if ((frag & kFlagMf) != 0 || (frag & kFragOffsetMask) != 0) {
    ++g_stats.rx_fragments;
    return;
  }
  if (!ForUs(IpConfig(), p + 16)) {
    return;
  }
  ++g_stats.rx_packets;
  for (int i = 0; i < g_protocol_count; ++i) {
    if (g_protocols[i].number == p[9]) {
      g_protocols[i].handler(netif, p + 12, p + 16, p + ihl, total - ihl);
      return;
    }
  }
  ++g_stats.rx_no_proto;
}

bool IpSend(uint8_t protocol, const uint8_t dst[4], const uint8_t* payload,
            size_t len) {
  return Transmit(protocol, dst, payload, len, true);
}

bool IpSendNoBlock(uint8_t protocol, const uint8_t dst[4],
                   const uint8_t* payload, size_t len) {
  return Transmit(protocol, dst, payload, len, false);
}
