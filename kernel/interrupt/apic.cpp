#include "interrupt/apic.hpp"

#include "acpi/acpi.hpp"
#include "memory/paging.hpp"

namespace {

constexpr uint64_t kLocalApicSize = 0x1000;
constexpr uint32_t kRegId = 0x20;
constexpr uint32_t kRegVersion = 0x30;
constexpr uint32_t kRegTpr = 0x80;
constexpr uint32_t kRegEoi = 0xb0;
constexpr uint32_t kRegSvr = 0xf0;
constexpr uint32_t kSvrEnable = 1u << 8;

volatile uint32_t* g_lapic = nullptr;

uint32_t Read(uint32_t reg) { return g_lapic[reg / 4]; }
void Write(uint32_t reg, uint32_t value) { g_lapic[reg / 4] = value; }

}  // namespace

bool InitializeLocalApic() {
  const MadtInfo& madt = GetMadt();
  if (!madt.valid) {
    return false;
  }
  void* base = MapMmio(madt.local_apic_address, kLocalApicSize);
  if (base == nullptr) {
    return false;
  }
  g_lapic = static_cast<volatile uint32_t*>(base);
  Write(kRegTpr, 0);
  Write(kRegSvr, kSvrEnable | kInterruptVectorSpurious);
  return true;
}

uint32_t LocalApicId() { return Read(kRegId) >> 24; }

uint32_t LocalApicVersion() { return Read(kRegVersion); }

void LocalApicEoi() { Write(kRegEoi, 0); }
