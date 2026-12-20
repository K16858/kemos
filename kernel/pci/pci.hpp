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
constexpr uint16_t kPciCommandIntxDisable = 1u << 10;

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

// Fills the device table by scanning from the root bus of every host bridge
// (bus 0 without MCFG, the start bus of each MCFG entry otherwise), following
// PCI-PCI bridges through their firmware-assigned secondary bus numbers.
void InitializePci();
int PciDeviceCount();
const PciDevice& PciDeviceAt(int index);

// Returns the config space offset of capability `cap_id`, or 0 if absent.
uint8_t PciFindCapability(const PciDevice& dev, uint8_t cap_id);

// prog_if < 0 matches any programming interface.
const PciDevice* PciFindByClass(uint8_t class_code, uint8_t subclass,
                                int prog_if = -1);

// Enables memory space decoding and bus mastering.
void PciEnableMemoryAndBusMaster(const PciDevice& dev);

// Routes a single MSI message (fixed delivery, edge) to `vector` on the BSP,
// enables MSI and disables INTx. Returns false if the device has no MSI
// capability.
bool PciEnableMsi(const PciDevice& dev, uint8_t vector);

// Programs MSI-X table entry `entry` to deliver `vector` to the BSP, unmasks
// it, enables MSI-X (function mask cleared) and disables INTx. May be called
// once per entry. Returns false if the device has no MSI-X capability, the
// entry is out of range or the table cannot be mapped.
bool PciEnableMsix(const PciDevice& dev, int entry, uint8_t vector);

// Marks `dev` as owned by one driver. Returns false if it is already owned.
bool PciClaim(const PciDevice& dev);
void PciRelease(const PciDevice& dev);
const PciDevice* PciFindDevice(uint16_t seg, uint8_t bus, uint8_t dev,
                               uint8_t func);

// Clears the MSI enable bit and the bus master bit.
void PciDisableMsiAndBusMaster(const PciDevice& dev);
