#pragma once

#include "graphics/frame_buffer_config.hpp"

void InitializeFrameAllocator(const FrameBufferConfig& frame_buffer_config,
                              unsigned long long kernel_first,
                              unsigned long long kernel_last);
void* AllocPage();
unsigned long long FrameFreePages();
unsigned long long FrameUsedPages();
