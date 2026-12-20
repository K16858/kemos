#include "pci/pci.hpp"

#include "acpi/acpi.hpp"
#include "cpu/interrupt_guard.hpp"
#include "interrupt/apic.hpp"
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

PciDevice g_devices[kMaxPciDevices];
int g_device_count = 0;
bool g_table_full_reported = false;
bool g_claimed[kMaxPciDevices];

constexpr uint32_t kMsiAddressBase = 0xfee00000u;
constexpr uint16_t kMsiControlEnable = 1u << 0;
constexpr uint16_t kMsiControl64Bit = 1u << 7;
constexpr uint16_t kMsiControlPerVectorMask = 1u << 8;
constexpr uint16_t kMsiControlMultiMessageEnable = 7u << 4;
constexpr uint16_t kMsixControlTableSizeMask = 0x7ff;
constexpr uint16_t kMsixControlFunctionMask = 1u << 14;
constexpr uint16_t kMsixControlEnable = 1u << 15;
constexpr uint32_t kMsixBirMask = 7;
constexpr uint32_t kMsixEntrySize = 16;
constexpr uint32_t kMsixVectorControlMask = 1u << 0;

uint32_t MsiAddress() { return kMsiAddressBase | (LocalApicId() << 12); }

uint8_t Read8(const PciDevice& d, uint16_t off) {
  return PciRead8(d.segment, d.bus, d.device, d.function, off);
}

uint32_t Read32(const PciDevice& d, uint16_t off) {
  return PciRead32(d.segment, d.bus, d.device, d.function, off);
}

void Write32(const PciDevice& d, uint16_t off, uint32_t value) {
  PciWrite32(d.segment, d.bus, d.device, d.function, off, value);
}

// Sizes a BAR with the write-all-ones method. Memory and I/O decoding must be
// disabled by the caller. Returns the number of BAR slots consumed.
int DecodeBar(const PciDevice& d, int index, PciBar* bar) {
  const uint16_t off = 0x10 + index * 4;
  const uint32_t orig = Read32(d, off);
  Write32(d, off, 0xffffffffu);
  const uint32_t probe = Read32(d, off);
  Write32(d, off, orig);

  if (orig & 1) {
    bar->type = PciBarType::kIo;
    bar->base = orig & ~3u;
    bar->size = (~(probe & ~3u) + 1) & 0xffffu;
    return 1;
  }

  bar->type = PciBarType::kMemory;
  bar->prefetchable = (orig & 8) != 0;
  bar->is_64bit = ((orig >> 1) & 3) == 2;
  uint64_t mask = probe & ~0xfu;
  bar->base = orig & ~0xfu;
  if (!bar->is_64bit) {
    bar->size = (~mask + 1) & 0xffffffffu;
    return 1;
  }
  const uint16_t hi_off = off + 4;
  const uint32_t hi_orig = Read32(d, hi_off);
  Write32(d, hi_off, 0xffffffffu);
  const uint32_t hi_probe = Read32(d, hi_off);
  Write32(d, hi_off, hi_orig);
  mask |= static_cast<uint64_t>(hi_probe) << 32;
  bar->base |= static_cast<uint64_t>(hi_orig) << 32;
  bar->size = ~mask + 1;
  return 2;
}

void DecodeBars(PciDevice* d) {
  int num_bars = 0;
  if (d->header_type == 0) {
    num_bars = 6;
  } else if (d->header_type == 1) {
    num_bars = 2;
  }
  if (num_bars == 0) {
    return;
  }
  const uint16_t command =
      PciRead16(d->segment, d->bus, d->device, d->function, kPciCommand);
  PciWrite16(d->segment, d->bus, d->device, d->function, kPciCommand,
             command & ~(kPciCommandIo | kPciCommandMemory));
  for (int i = 0; i < num_bars;) {
    PciBar bar{};
    const int used = DecodeBar(*d, i, &bar);
    if (bar.size != 0) {
      d->bars[i] = bar;
    }
    i += used;
  }
  PciWrite16(d->segment, d->bus, d->device, d->function, kPciCommand, command);
}

uint16_t Read16(const PciDevice& d, uint16_t off) {
  return PciRead16(d.segment, d.bus, d.device, d.function, off);
}

void DisableIntx(const PciDevice& d) {
  PciWrite16(d.segment, d.bus, d.device, d.function, kPciCommand,
             Read16(d, kPciCommand) | kPciCommandIntxDisable);
}

void ClearControlBits(const PciDevice& d, uint16_t control_offset,
                      uint16_t bits) {
  PciWrite16(d.segment, d.bus, d.device, d.function, control_offset,
             Read16(d, control_offset) & ~bits);
}

void ScanBus(uint16_t seg, uint8_t bus);

void ScanFunction(uint16_t seg, uint8_t bus, uint8_t dev, uint8_t func) {
  const uint32_t id = PciRead32(seg, bus, dev, func, 0x00);
  if ((id & 0xffff) == 0xffff) {
    return;
  }
  if (g_device_count >= kMaxPciDevices) {
    if (!g_table_full_reported) {
      printk("pci: device table full (%d)\n", kMaxPciDevices);
      g_table_full_reported = true;
    }
    return;
  }

  PciDevice& d = g_devices[g_device_count++];
  d = PciDevice{};
  d.segment = seg;
  d.bus = bus;
  d.device = dev;
  d.function = func;
  d.vendor_id = id & 0xffff;
  d.device_id = id >> 16;
  const uint32_t class_reg = Read32(d, 0x08);
  d.revision = class_reg & 0xff;
  d.prog_if = (class_reg >> 8) & 0xff;
  d.subclass = (class_reg >> 16) & 0xff;
  d.class_code = class_reg >> 24;
  d.header_type = Read8(d, 0x0e) & 0x7f;
  d.interrupt_line = Read8(d, 0x3c);
  d.interrupt_pin = Read8(d, 0x3d);
  d.msi_offset = PciFindCapability(d, kPciCapMsi);
  d.msix_offset = PciFindCapability(d, kPciCapMsix);
  d.pcie_offset = PciFindCapability(d, kPciCapPcie);
  DecodeBars(&d);

  if (d.header_type == 1) {
    d.secondary_bus = Read8(d, 0x19);
    if (d.secondary_bus > bus) {
      ScanBus(seg, d.secondary_bus);
    }
  }
}

void ScanBus(uint16_t seg, uint8_t bus) {
  for (uint8_t dev = 0; dev < 32; ++dev) {
    if (PciRead16(seg, bus, dev, 0, 0x00) == 0xffff) {
      continue;
    }
    const bool multi = (PciRead8(seg, bus, dev, 0, 0x0e) & 0x80) != 0;
    for (uint8_t func = 0; func < (multi ? 8 : 1); ++func) {
      ScanFunction(seg, bus, dev, func);
    }
  }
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

uint8_t PciFindCapability(const PciDevice& dev, uint8_t cap_id) {
  const uint16_t status =
      PciRead16(dev.segment, dev.bus, dev.device, dev.function, 0x06);
  if ((status & (1u << 4)) == 0) {
    return 0;
  }
  uint8_t ptr = Read8(dev, 0x34) & 0xfc;
  // The list lives in the first 256 bytes, so it holds at most 48 entries.
  for (int i = 0; ptr != 0 && i < 48; ++i) {
    if (Read8(dev, ptr) == cap_id) {
      return ptr;
    }
    ptr = Read8(dev, ptr + 1) & 0xfc;
  }
  return 0;
}

void InitializePci() {
  g_device_count = 0;
  if (!PciUsesEcam()) {
    ScanBus(0, 0);
    return;
  }
  const McfgInfo& mcfg = GetMcfg();
  for (int i = 0; i < mcfg.num_entries; ++i) {
    ScanBus(mcfg.entries[i].segment, mcfg.entries[i].start_bus);
  }
}

int PciDeviceCount() { return g_device_count; }

const PciDevice& PciDeviceAt(int index) { return g_devices[index]; }

bool PciClaim(const PciDevice& dev) {
  InterruptGuard guard;
  bool& claimed = g_claimed[&dev - g_devices];
  if (claimed) {
    return false;
  }
  claimed = true;
  return true;
}

void PciRelease(const PciDevice& dev) {
  InterruptGuard guard;
  g_claimed[&dev - g_devices] = false;
}

const PciDevice* PciFindDevice(uint16_t seg, uint8_t bus, uint8_t dev,
                               uint8_t func) {
  for (int i = 0; i < g_device_count; ++i) {
    const PciDevice& d = g_devices[i];
    if (d.segment == seg && d.bus == bus && d.device == dev &&
        d.function == func) {
      return &d;
    }
  }
  return nullptr;
}

const PciDevice* PciFindByClass(uint8_t class_code, uint8_t subclass,
                                int prog_if) {
  for (int i = 0; i < g_device_count; ++i) {
    const PciDevice& d = g_devices[i];
    if (d.class_code == class_code && d.subclass == subclass &&
        (prog_if < 0 || d.prog_if == prog_if)) {
      return &d;
    }
  }
  return nullptr;
}

void PciEnableMemoryAndBusMaster(const PciDevice& dev) {
  const uint16_t command =
      PciRead16(dev.segment, dev.bus, dev.device, dev.function, kPciCommand);
  PciWrite16(dev.segment, dev.bus, dev.device, dev.function, kPciCommand,
             command | kPciCommandMemory | kPciCommandBusMaster);
}

bool PciEnableMsi(const PciDevice& dev, uint8_t vector) {
  if (dev.msi_offset == 0) {
    return false;
  }
  const uint16_t cap = dev.msi_offset;
  if (dev.msix_offset != 0) {
    ClearControlBits(dev, dev.msix_offset + 2, kMsixControlEnable);
  }
  const uint16_t control = Read16(dev, cap + 2);
  const bool is_64bit = (control & kMsiControl64Bit) != 0;
  uint16_t data_offset = cap + 8;
  Write32(dev, cap + 4, MsiAddress());
  if (is_64bit) {
    Write32(dev, cap + 8, 0);
    data_offset = cap + 12;
  }
  PciWrite16(dev.segment, dev.bus, dev.device, dev.function, data_offset,
             vector);
  if ((control & kMsiControlPerVectorMask) != 0) {
    Write32(dev, data_offset + 4, 0);
  }
  PciWrite16(dev.segment, dev.bus, dev.device, dev.function, cap + 2,
             (control & ~kMsiControlMultiMessageEnable) | kMsiControlEnable);
  DisableIntx(dev);
  return true;
}

bool PciEnableMsix(const PciDevice& dev, int entry, uint8_t vector) {
  if (dev.msix_offset == 0) {
    return false;
  }
  const uint16_t cap = dev.msix_offset;
  const uint16_t control = Read16(dev, cap + 2);
  const uint32_t count = (control & kMsixControlTableSizeMask) + 1u;
  if (entry < 0 || static_cast<uint32_t>(entry) >= count) {
    return false;
  }
  const uint32_t table = Read32(dev, cap + 4);
  const PciBar& bar = dev.bars[table & kMsixBirMask];
  if (bar.type != PciBarType::kMemory) {
    return false;
  }
  const uint32_t table_offset = table & ~kMsixBirMask;
  volatile uint32_t* regs = static_cast<volatile uint32_t*>(
      MapMmio(bar.base + table_offset, count * kMsixEntrySize));
  if (regs == nullptr) {
    return false;
  }

  if (dev.msi_offset != 0) {
    ClearControlBits(dev, dev.msi_offset + 2, kMsiControlEnable);
  }
  PciWrite16(dev.segment, dev.bus, dev.device, dev.function, cap + 2,
             control | kMsixControlEnable | kMsixControlFunctionMask);
  volatile uint32_t* e = regs + entry * (kMsixEntrySize / 4);
  e[3] = kMsixVectorControlMask;
  e[0] = MsiAddress();
  e[1] = 0;
  e[2] = vector;
  e[3] = 0;
  PciWrite16(dev.segment, dev.bus, dev.device, dev.function, cap + 2,
             (control | kMsixControlEnable) & ~kMsixControlFunctionMask);
  DisableIntx(dev);
  return true;
}

void PciDisableMsiAndBusMaster(const PciDevice& dev) {
  if (dev.msi_offset != 0) {
    ClearControlBits(dev, dev.msi_offset + 2, kMsiControlEnable);
  }
  ClearControlBits(dev, kPciCommand, kPciCommandBusMaster);
}
