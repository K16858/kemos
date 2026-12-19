#include "interrupt/timer.hpp"

#include "acpi/acpi.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "proc/process.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"
#include "task/task.hpp"

namespace {

constexpr uint32_t kPmTimerFrequency = 3579545;
constexpr uint32_t kCalibrationMs = 50;
constexpr uint32_t kTimerFrequency = 100;
constexpr uint64_t kCursorBlinkInterval = 50;

volatile uint64_t g_tick = 0;
Console* g_console = nullptr;
uint64_t g_last_blink_tick = 0;

uint32_t g_lapic_timer_hz = 0;

uint32_t CalibrateLapicTimer() {
  const FadtInfo& fadt = GetFadt();
  if (!fadt.valid || fadt.pm_timer_port == 0) {
    return 0;
  }
  const uint16_t port = static_cast<uint16_t>(fadt.pm_timer_port);
  const uint32_t mask = fadt.pm_timer_32bit ? 0xffffffffu : 0x00ffffffu;
  const uint32_t target = kPmTimerFrequency / 1000 * kCalibrationMs;

  LocalApicTimerStartOneShot();
  const uint32_t start = IoIn32(port);
  while (((IoIn32(port) - start) & mask) < target) {
  }
  return LocalApicTimerElapsed() / kCalibrationMs * 1000;
}

}  // namespace

extern "C" void IntHandlerTimer_C(uint64_t cs) {
  ++g_tick;
  LocalApicEoi();
  if (TimerBlinkDue()) {
    ShellWake();
  }
  SchedulerTick(g_tick);
  if ((cs & 3) == 3 && TaskKillRequested()) {
    __asm__ volatile("sti");
    ProcessExit(kExitKilled);
  }
}

void InitializeTimer() {
  g_lapic_timer_hz = CalibrateLapicTimer();
  if (g_lapic_timer_hz == 0) {
    printk("LAPIC timer calibration failed\n");
    return;
  }
  LocalApicTimerStartPeriodic(g_lapic_timer_hz / kTimerFrequency,
                              kInterruptVectorTimer);
}

uint32_t TimerLapicFrequency() {
  return g_lapic_timer_hz;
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
  SleepTicks((static_cast<uint64_t>(ms) * kTimerFrequency + 999) / 1000);
}

bool TimerBlinkDue() {
  return g_console != nullptr &&
         g_tick - g_last_blink_tick >= kCursorBlinkInterval;
}

void TimerPoll() {
  if (!TimerBlinkDue()) {
    return;
  }
  g_last_blink_tick = g_tick;
  g_console->BlinkCursor();
}
