#pragma once

#include "graphics/frame_buffer_config.hpp"

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last,
                              unsigned long long boot_first,
                              unsigned long long boot_last);
// Frees the boot block below keep_first; the pages from keep_first on stay reserved.
void ReleaseBootMemory(unsigned long long keep_first);
enum class FreeResult { kOk, kMisaligned, kNotManaged, kDoubleFree };

// 物理アドレスを返す。失敗時は0
unsigned long long AllocPage();
// count個の物理連続ページの先頭を返す。失敗時は0
unsigned long long AllocPages(unsigned long long count);
FreeResult FreePage(unsigned long long phys);
unsigned long long FrameFreePages();
unsigned long long FrameUsedPages();
