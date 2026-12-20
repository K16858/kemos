#pragma once

#include <cstdint>

// Realtek RTL8111/8168 Gigabit Ethernet driver (polling, C+ descriptors).
// Binds to the first 10ec:8168 device; prints one boot line per init step.
void InitializeRtl8168();

// Register snapshot and the chip's tally counters, for bring-up on real
// hardware. tally_ok is false when the counter dump did not complete.
struct Rtl8168Diag {
  uint32_t xid;
  uint8_t cr;
  uint32_t tcr;
  uint32_t rcr;
  uint16_t isr;
  uint8_t phy_status;
  uint32_t misc;
  uint8_t mcu;
  uint32_t tx_owned;
  uint64_t rx_ipv4;
  uint64_t rx_arp;
  uint64_t rx_other;
  uint32_t last_ipv4_len;    // descriptor length, FCS included
  uint32_t last_ipv4_total;  // IPv4 total length field
  bool tally_ok;
  uint64_t tx_ok;
  uint64_t rx_ok;
  uint64_t tx_err;
  uint32_t rx_err;
  uint16_t rx_missed;
  uint16_t align_err;
  uint64_t rx_unicast;
  uint64_t rx_broadcast;
  uint32_t rx_multicast;
  uint16_t tx_aborted;
  uint16_t tx_underrun;
};

// Returns false when no RTL8168 was initialized.
bool Rtl8168GetDiag(Rtl8168Diag* diag);
