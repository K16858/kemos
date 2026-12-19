#pragma once

#include <cstdint>

constexpr int kMaxPciDevices = 128;
constexpr int kPciMaxBars = 6;

constexpr uint8_t kPciCapMsi = 0x05;
constexpr uint8_t kPciCapPcie = 0x10;
constexpr uint8_t kPciCapMsix = 0x11;

constexpr uint16_t kPciCommand = 0x04;
constexpr uint16_t kPciCommandIo = 1u << 0;
constexpr uint16_t kPciCommandMemory = 1u << 1;
constexpr uint16_t kPciCommandBusMaster = 1u << 2;

enum class PciBarType : uint8_t { kNone, kMemory, kIo };

struct PciBar {
  PciBarType type;
  bool is_64bit;
  bool prefetchable;
  uint64_t base;
  uint64_t size;
};

struct PciDevice {
  uint16_t segment;
  uint8_t bus;
  uint8_t device;
  uint8_t function;
  uint16_t vendor_id;
  uint16_t device_id;
  uint8_t class_code;
  uint8_t subclass;
  uint8_t prog_if;
  uint8_t revision;
  uint8_t header_type;
  uint8_t interrupt_line;
  uint8_t interrupt_pin;
  uint8_t secondary_bus;
  uint8_t msi_offset;
  uint8_t msix_offset;
  uint8_t pcie_offset;
  PciBar bars[kPciMaxBars];
};

// Configuration space access. Uses ECAM when ACPI provides an MCFG table,
// otherwise legacy port I/O (0xCF8/0xCFC, segment 0 only). Reads of an
// unreachable location return all ones.
uint8_t PciRead8(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                 uint16_t offset);
uint16_t PciRead16(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                   uint16_t offset);
uint32_t PciRead32(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                   uint16_t offset);
void PciWrite16(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                uint16_t offset, uint16_t value);
void PciWrite32(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func,
                uint16_t offset, uint32_t value);

bool PciUsesEcam();
