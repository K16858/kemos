#include "pci/pci.hpp"

#include "acpi/acpi.hpp"
#include "interrupt/asmfunc.h"
#include "memory/paging.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint16_t kConfigAddress = 0xCF8;
constexpr uint16_t kConfigData = 0xCFC;
constexpr uint64_t kEcamBusSize = 1ull << 20;
constexpr int kBusesPerSegment = 256;

// ECAM windows are mapped lazily, one bus (1 MiB) at a time, so that only
// buses that are actually scanned consume page tables.
volatile uint8_t* g_ecam_windows[kMaxEcamEntries][kBusesPerSegment];

uint32_t LegacyAddress(uint8_t bus, uint8_t dev, uint8_t func,
                       uint16_t offset) {
  return 0x80000000u | (static_cast<uint32_t>(bus) << 16) |
         (static_cast<uint32_t>(dev) << 11) |
         (static_cast<uint32_t>(func) << 8) | (offset & 0xfcu);
}

volatile uint8_t* EcamPointer(uint16_t seg, uint8_t bus, uint8_t dev,
                              uint8_t func, uint16_t offset) {
  const McfgInfo& mcfg = GetMcfg();
  for (int i = 0; i < mcfg.num_entries; ++i) {
    const EcamInfo& e = mcfg.entries[i];
    if (e.segment != seg || bus < e.start_bus || bus > e.end_bus) {
      continue;
    }
    volatile uint8_t*& window = g_ecam_windows[i][bus];
    if (window == nullptr) {
      const uint64_t phys =
          e.base + static_cast<uint64_t>(bus - e.start_bus) * kEcamBusSize;
      window = static_cast<volatile uint8_t*>(MapMmio(phys, kEcamBusSize));
      if (window == nullptr) {
        printk("pci: failed to map ECAM bus %02x\n", bus);
        return nullptr;
      }
    }
    return window + ((static_cast<uint32_t>(dev) << 15) |
                     (static_cast<uint32_t>(func) << 12) | (offset & 0xfffu));
  }
  return nullptr;
}

}  // namespace

bool PciUsesEcam() {
  return GetMcfg().valid && GetMcfg().num_entries > 0;
}

uint8_t PciRead8(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                 uint16_t offset) {
  if (PciUsesEcam()) {
    volatile uint8_t* p = EcamPointer(seg, bus, dev, func, offset);
    return p != nullptr ? *p : 0xff;
  }
  if (seg != 0) {
    return 0xff;
  }
  IoOut32(kConfigAddress, LegacyAddress(bus, dev, func, offset));
  return IoIn8(kConfigData + (offset & 3));
}

uint16_t PciRead16(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                   uint16_t offset) {
  if (PciUsesEcam()) {
    volatile uint8_t* p = EcamPointer(seg, bus, dev, func, offset);
    return p != nullptr ? *reinterpret_cast<volatile uint16_t*>(p) : 0xffff;
  }
  if (seg != 0) {
    return 0xffff;
  }
  IoOut32(kConfigAddress, LegacyAddress(bus, dev, func, offset));
  return IoIn16(kConfigData + (offset & 2));
}

uint32_t PciRead32(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                   uint16_t offset) {
  if (PciUsesEcam()) {
    volatile uint8_t* p = EcamPointer(seg, bus, dev, func, offset);
    return p != nullptr ? *reinterpret_cast<volatile uint32_t*>(p)
                        : 0xffffffffu;
  }
  if (seg != 0) {
    return 0xffffffffu;
  }
  IoOut32(kConfigAddress, LegacyAddress(bus, dev, func, offset));
  return IoIn32(kConfigData);
}

void PciWrite16(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                uint16_t offset, uint16_t value) {
  if (PciUsesEcam()) {
    volatile uint8_t* p = EcamPointer(seg, bus, dev, func, offset);
    if (p != nullptr) {
      *reinterpret_cast<volatile uint16_t*>(p) = value;
    }
    return;
  }
  if (seg != 0) {
    return;
  }
  IoOut32(kConfigAddress, LegacyAddress(bus, dev, func, offset));
  IoOut16(kConfigData + (offset & 2), value);
}

void PciWrite32(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                uint16_t offset, uint32_t value) {
  if (PciUsesEcam()) {
    volatile uint8_t* p = EcamPointer(seg, bus, dev, func, offset);
    if (p != nullptr) {
      *reinterpret_cast<volatile uint32_t*>(p) = value;
    }
    return;
  }
  if (seg != 0) {
    return;
  }
  IoOut32(kConfigAddress, LegacyAddress(bus, dev, func, offset));
  IoOut32(kConfigData, value);
}
