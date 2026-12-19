#pragma once

#include <cstdint>

#include "net/netif.hpp"

constexpr uint8_t kLocalIp[4] = {10, 0, 2, 15};

// Handles an ARP payload (the frame minus its Ethernet header).
void ArpReceive(NetIf& netif, const uint8_t* payload, size_t len);

// Broadcasts an ARP request for `ip` on `netif`.
bool ArpRequest(NetIf& netif, const uint8_t ip[4]);
// Looks `ip` up in the table filled from received replies.
bool ArpLookup(const uint8_t ip[4], uint8_t mac[6]);
