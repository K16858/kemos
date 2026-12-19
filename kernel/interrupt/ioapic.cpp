#include "interrupt/ioapic.hpp"

#include "interrupt/apic.hpp"
#include "memory/paging.hpp"

namespace {

constexpr uint64_t kIoApicSize = 0x1000;
constexpr uint32_t kRegSelect = 0x00;
constexpr uint32_t kRegWindow = 0x10;
constexpr uint32_t kRegId = 0x00;
constexpr uint32_t kRegVersion = 0x01;
constexpr uint32_t kRegRedirection = 0x10;
constexpr uint32_t kRedirectionMasked = 1u << 16;
constexpr uint32_t kRedirectionActiveLow = 1u << 13;
constexpr uint32_t kRedirectionLevel = 1u << 15;

struct IoApic {
  volatile uint32_t* base;
  IoApicDetail detail;
};

IoApic g_ioapics[kMaxIoApics];
int g_ioapic_count = 0;
IoApicRoute g_routes[kMaxIoApicRoutes];
int g_route_count = 0;

uint32_t Read(const IoApic& apic, uint32_t reg) {
  apic.base[kRegSelect / 4] = reg;
  return apic.base[kRegWindow / 4];
}

void Write(const IoApic& apic, uint32_t reg, uint32_t value) {
  apic.base[kRegSelect / 4] = reg;
  apic.base[kRegWindow / 4] = value;
}

const IoApic* FindIoApic(uint32_t gsi) {
  for (int i = 0; i < g_ioapic_count; ++i) {
    const IoApicDetail& d = g_ioapics[i].detail;
    if (gsi >= d.gsi_base && gsi - d.gsi_base <= d.max_entries) {
      return &g_ioapics[i];
    }
  }
  return nullptr;
}

}  // namespace

bool InitializeIoApic() {
  const MadtInfo& madt = GetMadt();
  if (!madt.valid) {
    return false;
  }
  g_ioapic_count = 0;
  g_route_count = 0;
  for (int i = 0; i < madt.num_ioapics; ++i) {
    void* base = MapMmio(madt.ioapics[i].address, kIoApicSize);
    if (base == nullptr) {
      return false;
    }
    IoApic& apic = g_ioapics[g_ioapic_count++];
    apic.base = static_cast<volatile uint32_t*>(base);
    const uint32_t version = Read(apic, kRegVersion);
    apic.detail.id = static_cast<uint8_t>(Read(apic, kRegId) >> 24);
    apic.detail.version = static_cast<uint8_t>(version & 0xff);
    apic.detail.max_entries = static_cast<uint8_t>((version >> 16) & 0xff);
    apic.detail.gsi_base = madt.ioapics[i].gsi_base;
    for (uint32_t n = 0; n <= apic.detail.max_entries; ++n) {
      Write(apic, kRegRedirection + 2 * n + 1, 0);
      Write(apic, kRegRedirection + 2 * n, kRedirectionMasked);
    }
  }
  return g_ioapic_count > 0;
}

bool IoApicRouteIsaIrq(uint8_t irq, uint8_t vector) {
  if (g_route_count >= kMaxIoApicRoutes) {
    return false;
  }
  uint32_t gsi = irq;
  bool active_low = false;
  bool level = false;
  const MadtInfo& madt = GetMadt();
  for (int i = 0; i < madt.num_overrides; ++i) {
    const IntOverrideInfo& o = madt.overrides[i];
    if (o.bus == 0 && o.source == irq) {
      gsi = o.gsi;
      active_low = (o.flags & 0x3) == 0x3;
      level = ((o.flags >> 2) & 0x3) == 0x3;
      break;
    }
  }
  const IoApic* apic = FindIoApic(gsi);
  if (apic == nullptr) {
    return false;
  }
  const uint32_t pin = gsi - apic->detail.gsi_base;
  uint32_t low = vector;
  if (active_low) {
    low |= kRedirectionActiveLow;
  }
  if (level) {
    low |= kRedirectionLevel;
  }
  Write(*apic, kRegRedirection + 2 * pin + 1, LocalApicId() << 24);
  Write(*apic, kRegRedirection + 2 * pin, low);
  g_routes[g_route_count++] = {irq, gsi, vector, active_low, level};
  return true;
}

int IoApicCount() { return g_ioapic_count; }

IoApicDetail IoApicGetDetail(int index) { return g_ioapics[index].detail; }

int IoApicRouteCount() { return g_route_count; }

const IoApicRoute& IoApicGetRoute(int index) { return g_routes[index]; }
