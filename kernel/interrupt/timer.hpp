#pragma once

#include <cstdint>

void InitializeTimer();
uint64_t TimerGetTicks();
uint32_t TimerFrequency();
void SleepMs(uint32_t ms);
void TimerPoll();
