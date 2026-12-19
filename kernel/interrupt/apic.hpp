#pragma once

#include <cstdint>

constexpr uint8_t kInterruptVectorSpurious = 0xff;

bool InitializeLocalApic();
uint32_t LocalApicId();
uint32_t LocalApicVersion();
void LocalApicEoi();
