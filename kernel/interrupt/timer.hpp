#pragma once

#include <cstdint>

#include "graphics/console.hpp"

void InitializeTimer();
void SetTimerConsole(Console* console);
uint64_t TimerGetTicks();
uint32_t TimerFrequency();
uint32_t TimerLapicFrequency();
void SleepMs(uint32_t ms);
bool TimerBlinkDue();
void TimerPoll();
