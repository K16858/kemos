#pragma once

#include <cstdint>

#include "graphics/frame_buffer_config.hpp"
#include "graphics/graphics.hpp"
#include "graphics/pixel_buffer.hpp"
#include "graphics/rect.hpp"

void InitializeScreen(const FrameBufferConfig& config);
const FrameBufferConfig& ScreenConfig();
uint32_t PackColor(PixelFormat format, const PixelColor& color);
void ScreenFill(uint32_t pixel);
// src は画面と同じ座標系・同じstrideの背面バッファ。r の範囲だけ転送する
void ScreenBlit(const PixelBuffer& src, const Rect& r);
