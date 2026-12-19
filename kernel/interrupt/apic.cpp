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
constexpr uint32_t kRegLvtTimer = 0x320;
constexpr uint32_t kRegTimerInitialCount = 0x380;
constexpr uint32_t kRegTimerCurrentCount = 0x390;
constexpr uint32_t kRegTimerDivide = 0x3e0;
constexpr uint32_t kSvrEnable = 1u << 8;
constexpr uint32_t kLvtMasked = 1u << 16;
constexpr uint32_t kLvtPeriodic = 1u << 17;
constexpr uint32_t kTimerDivideBy16 = 0x3;
constexpr uint32_t kTimerMaxCount = 0xffffffff;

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

void LocalApicTimerStartOneShot() {
  Write(kRegTimerDivide, kTimerDivideBy16);
  Write(kRegLvtTimer, kLvtMasked);
  Write(kRegTimerInitialCount, kTimerMaxCount);
}

uint32_t LocalApicTimerElapsed() {
  return kTimerMaxCount - Read(kRegTimerCurrentCount);
}

void LocalApicTimerStartPeriodic(uint32_t count, uint8_t vector) {
  Write(kRegTimerDivide, kTimerDivideBy16);
  Write(kRegLvtTimer, kLvtPeriodic | vector);
  Write(kRegTimerInitialCount, count);
}
