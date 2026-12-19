#pragma once

#include "graphics/frame_buffer_config.hpp"

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last,
                              unsigned long long boot_first,
                              unsigned long long boot_last);
void ReleaseBootMemory();
enum class FreeResult { kOk, kMisaligned, kNotManaged, kDoubleFree };

// 物理アドレスを返す。失敗時は0
unsigned long long AllocPage();
FreeResult FreePage(unsigned long long phys);
unsigned long long FrameFreePages();
unsigned long long FrameUsedPages();
