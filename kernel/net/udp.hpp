#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t kUdpMaxPayload = 1472;

struct UdpSocket;

// Registers the UDP handler with the IP layer.
void InitializeUdp();

// Binds a socket to `local_port` (0 picks an ephemeral port). Returns nullptr
// when the port is taken or the socket table is full.
UdpSocket* UdpOpen(uint16_t local_port);
void UdpClose(UdpSocket* socket);
uint16_t UdpLocalPort(const UdpSocket* socket);

// Task context only (may block on ARP, see IpSend).
bool UdpSendTo(UdpSocket* socket, const uint8_t dst_ip[4], uint16_t dst_port,
               const uint8_t* data, size_t len);

// Task context only. Waits up to `timeout_ms` for a datagram and copies it
// (truncated to `cap`). Returns its length, or -1 on timeout. Datagrams are
// copied into a per-socket queue by the receive path and dropped when it is
// full.
int UdpRecvFrom(UdpSocket* socket, uint8_t* buf, size_t cap, uint8_t src_ip[4],
                uint16_t* src_port, uint32_t timeout_ms);
