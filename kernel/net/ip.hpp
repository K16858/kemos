#pragma once

#include <cstddef>
#include <cstdint>

#include "net/netif.hpp"

constexpr size_t kIpHeaderLen = 20;
constexpr size_t kIpMtu = 1500;
constexpr size_t kIpMaxPayload = kIpMtu - kIpHeaderLen;

constexpr uint8_t kIpProtoIcmp = 1;
constexpr uint8_t kIpProtoTcp = 6;
constexpr uint8_t kIpProtoUdp = 17;

struct Ipv4Config {
  uint8_t ip[4];
  uint8_t mask[4];
  uint8_t gateway[4];
  uint8_t dns[4];
  uint8_t ntp[4];  // all zero when DHCP offered no NTP server
  // Lease length from DHCP in seconds (recorded only, never renewed).
  uint32_t lease_secs;
};

struct IpStats {
  uint64_t rx_packets;
  uint64_t rx_bad;       // short, wrong version or bad header checksum
  uint64_t rx_fragments;  // dropped: no reassembly
  uint64_t rx_no_proto;
  uint64_t tx_packets;
  uint64_t tx_no_route;
  uint64_t tx_arp_failed;
};

// Called from the receive path (devpoll task); must not block. `payload` is
// only valid during the call. `netif` is the receiving interface.
using IpProtocolHandler = void (*)(NetIf& netif, const uint8_t* src,
                                   const uint8_t* dst, const uint8_t* payload,
                                   size_t len);

// Registers the handler for an IP protocol number (ICMP, UDP, later TCP).
bool IpRegisterProtocol(uint8_t protocol, IpProtocolHandler handler);

// Entry point for the IPv4 ethertype; `payload` is the Ethernet payload.
void IpReceive(NetIf& netif, const uint8_t* payload, size_t len);

// Copy of the current interface configuration (all zero until configured).
Ipv4Config IpConfig();
void IpSetConfig(const Ipv4Config& config);
IpStats IpGetStats();

// Sends one datagram from the configured address. Picks the next hop (on-link
// destination or gateway), resolves it with ARP and may block up to a few
// seconds, so it must be called from a task other than devpoll. Broadcast
// destinations need no ARP. No fragmentation: len <= kIpMaxPayload.
bool IpSend(uint8_t protocol, const uint8_t dst[4], const uint8_t* payload,
            size_t len);
// Like IpSend but never blocks: fails when the next hop is not in the ARP
// cache. For replies sent from the receive path.
bool IpSendNoBlock(uint8_t protocol, const uint8_t dst[4],
                   const uint8_t* payload, size_t len);

// Internet checksum helpers; Add may be chained (even-length chunks except
// the last).
uint32_t NetChecksumAdd(uint32_t sum, const uint8_t* data, size_t len);
uint16_t NetChecksumFinish(uint32_t sum);
