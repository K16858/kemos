#pragma once

#include "graphics/frame_buffer_config.hpp"

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last);
enum class FreeResult { kOk, kMisaligned, kNotManaged, kDoubleFree };

void* AllocPage();
FreeResult FreePage(void* page);
unsigned long long FrameFreePages();
unsigned long long FrameUsedPages();
