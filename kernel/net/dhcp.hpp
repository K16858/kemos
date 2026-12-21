#pragma once

// Runs DHCP (DISCOVER, OFFER, REQUEST, ACK) on the first interface and applies
// the result with IpSetConfig(): address, mask, router and DNS from the
// options. Task context only; runs are serialized. The lease time is recorded in
// Ipv4Config::lease_secs.
// Returns nullptr on success, otherwise a static error message.
const char* DhcpAcquire();

// Creates a task that runs DhcpAcquire() once (boot-time configuration), logs
// failures, then keeps the lease: unicast renewal at T1 (1/2 of the lease),
// broadcast rebinding at T2 (7/8), and deconfiguration when it expires.
// With wait_user_nic it first waits for the user-space NIC driver to report
// link up.
void StartDhcp(bool wait_user_nic);
