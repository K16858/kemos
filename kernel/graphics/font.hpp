#pragma once

#include "graphics/graphics.hpp"
#include "graphics/frame_buffer_config.hpp"

struct Glyph {
  const uint8_t* bitmap;
  int cells;
};

// bitmap は 1 行が cells バイトの 16 行。未収録の文字は枠を返す
Glyph LookupGlyph(char32_t cp);

void WriteAscii(const FrameBufferConfig& config, int x, int y, char c,
                const PixelColor& color);
void WriteAscii(PixelWriter& writer, int x, int y, char c,
                const PixelColor& color);

void WriteString(const FrameBufferConfig& config, int x, int y, const char* s,
                 const PixelColor& color);
void WriteString(PixelWriter& writer, int x, int y, const char* s,
                 const PixelColor& color);
