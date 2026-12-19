#pragma once

#include <cstdint>

// Intel 8254x/82574 (e1000/e1000e) Ethernet driver, legacy descriptor format.
//
// Supported (see kDevices in e1000.cpp): 82540EM (8086:100e, QEMU `pc`) and
// 82574L (8086:10d3, QEMU `q35` e1000e).
//
// Real I217/I219 (PCH LAN) parts are NOT supported yet. They share the TX/RX
// ring layout but additionally need: ULP (ultra low power) exit via the ME
// interface or FEXTNVM7/H2ME, PHY access through MDIC with the PHY semaphore
// (SW/FW sync, EXTCNF_CTRL), the NVM through the flash (GbE region) instead of
// EERD, and the LANPHYPC toggle before the PHY responds.
void InitializeE1000();

// Interrupt mode chosen at init: MSI when the device has the capability,
// polling otherwise. Frames are drained by NetIfPoll() in both modes; MSI only
// wakes the main loop from hlt.
enum class E1000Mode { kNone, kMsi, kPolling };
E1000Mode E1000GetMode();
uint64_t E1000IrqCount();
