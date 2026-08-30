#pragma once

#include <cstdint>

void InitializeTimer();
uint64_t TimerGetTicks();
void TimerPoll();
