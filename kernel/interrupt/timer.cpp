#include "interrupt/timer.hpp"

#include "interrupt/asmfunc.h"
#include "interrupt/pic.hpp"

namespace {

constexpr uint16_t kPitChannel0 = 0x0040;
constexpr uint16_t kPitCommand = 0x0043;
constexpr uint32_t kPitBaseFrequency = 1193182;
constexpr uint32_t kTimerFrequency = 100;

volatile uint64_t g_tick = 0;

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
  NotifyEndOfInterrupt();
}

void InitializeTimer() {
  ConfigurePIT();
  EnableTimerInterrupt();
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

void TimerPoll() {}
