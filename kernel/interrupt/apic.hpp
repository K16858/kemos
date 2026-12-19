#pragma once

#include <cstdint>

constexpr uint8_t kInterruptVectorSpurious = 0xff;

bool InitializeLocalApic();
uint32_t LocalApicId();
uint32_t LocalApicVersion();
void LocalApicEoi();
void LocalApicTimerStartOneShot();
uint32_t LocalApicTimerElapsed();
void LocalApicTimerStartPeriodic(uint32_t count, uint8_t vector);
