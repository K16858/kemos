#pragma once

#include <cstdint>

#include "graphics/console.hpp"

void InitializeTimer();
void SetTimerConsole(Console* console);
uint64_t TimerGetTicks();
uint32_t TimerFrequency();
void SleepMs(uint32_t ms);
void TimerPoll();
