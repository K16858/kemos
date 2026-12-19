#pragma once

#include <cstdint>

constexpr uint16_t kKernelCS = 1 << 3;
constexpr uint16_t kKernelSS = 2 << 3;
// SYSRET は STAR の基準セレクタ(kKernelSS)から SS=+8, CS=+16 を取る
constexpr uint16_t kUserSS = (3 << 3) | 3;
constexpr uint16_t kUserCS = (4 << 3) | 3;
constexpr uint16_t kKernelTSS = 5 << 3;

void SetupSegments();
// 特権レベル3からの割り込みで切り替わる先(TSS.RSP0)
void SetKernelStack(uint64_t top);
