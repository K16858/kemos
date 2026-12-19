#pragma once

#include <cstdint>

constexpr uint32_t kFpuAreaSize = 512;

// CR0/CR4をSSE有効に設定し、新規タスク用の初期状態を作る
void FpuInit();
// 16バイト境界へ揃えた512バイト領域に初期状態を書く
void FpuInitArea(uint8_t* area);
void FpuSave(uint8_t* area);
void FpuRestore(const uint8_t* area);
