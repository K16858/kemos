#pragma once

#include <cstdint>

#include "graphics/frame_buffer_config.hpp"
#include "graphics/graphics.hpp"

void InitializeScreen(const FrameBufferConfig& config);
const FrameBufferConfig& ScreenConfig();
uint32_t PackColor(PixelFormat format, const PixelColor& color);
void ScreenFill(uint32_t pixel);
