#pragma once

#include <cstdint>

constexpr uint16_t kKernelCS = 1 << 3;
constexpr uint16_t kKernelSS = 2 << 3;
constexpr uint16_t kKernelTSS = 3 << 3;

void SetupSegments();
