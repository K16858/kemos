#pragma once

#include <cstdint>

#include "net/netif.hpp"

// Handles an ARP payload (the frame minus its Ethernet header).
void ArpReceive(NetIf& netif, const uint8_t* payload, size_t len);

// Broadcasts an ARP request for `ip` on `netif`.
bool ArpRequest(NetIf& netif, const uint8_t ip[4]);
// Looks `ip` up in the table filled from received replies.
bool ArpLookup(const uint8_t ip[4], uint8_t mac[6]);
// Task context only: sends requests (repeated while waiting) and sleeps until
// `ip` is resolved or `timeout_ms` passes. The receive path fills the cache.
bool ArpResolve(NetIf& netif, const uint8_t ip[4], uint8_t mac[6],
                uint32_t timeout_ms);
