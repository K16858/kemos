#include "interrupt/timer.hpp"

#include "interrupt/asmfunc.h"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint16_t kPitChannel0 = 0x0040;
constexpr uint16_t kPitCommand = 0x0043;
constexpr uint32_t kPitBaseFrequency = 1193182;
constexpr uint32_t kTimerFrequency = 100;
constexpr uint64_t kCursorBlinkInterval = 50;

volatile uint64_t g_tick = 0;
Console* g_console = nullptr;
uint64_t g_last_blink_tick = 0;

void ConfigurePIT() {
  const uint32_t divisor = kPitBaseFrequency / kTimerFrequency;
  const uint8_t low = static_cast<uint8_t>(divisor & 0xff);
  const uint8_t high = static_cast<uint8_t>((divisor >> 8) & 0xff);

  IoOut8(kPitCommand, 0x36);
  IoOut8(kPitChannel0, low);
  IoOut8(kPitChannel0, high);
}

}  // namespace

extern "C" void IntHandlerTimer_C() {
  ++g_tick;
  LocalApicEoi();
}

void InitializeTimer() {
  ConfigurePIT();
  if (!IoApicRouteIsaIrq(0, kInterruptVectorTimer)) {
    printk("timer IRQ routing failed\n");
  }
}

void SetTimerConsole(Console* console) {
  g_console = console;
  g_last_blink_tick = g_tick;
}

uint64_t TimerGetTicks() {
  return g_tick;
}

uint32_t TimerFrequency() {
  return kTimerFrequency;
}

void SleepMs(uint32_t ms) {
  const uint64_t start = g_tick;
  const uint64_t wait_ticks =
      (static_cast<uint64_t>(ms) * kTimerFrequency + 999) / 1000;
  while (g_tick - start < wait_ticks) {
    __asm__("hlt");
  }
}

void TimerPoll() {
  if (g_console == nullptr) {
    return;
  }
  if (g_tick - g_last_blink_tick < kCursorBlinkInterval) {
    return;
  }
  g_last_blink_tick = g_tick;
  g_console->BlinkCursor();
}
