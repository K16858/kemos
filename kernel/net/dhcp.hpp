#pragma once

// Runs DHCP (DISCOVER, OFFER, REQUEST, ACK) on the first interface and applies
// the result with IpSetConfig(): address, mask, router and DNS from the
// options. Task context only; runs are serialized. The lease time is only
// recorded in Ipv4Config::lease_secs: there is no renewal or rebind yet.
// Returns nullptr on success, otherwise a static error message.
const char* DhcpAcquire();

// Creates a task that runs DhcpAcquire() once (boot-time configuration) and
// logs failures.
void StartDhcp();
