#pragma once

#include <cstdint>

#include "graphics/frame_buffer_config.hpp"

struct PixelColor {
  uint8_t r, g, b;
};

class PixelWriter {
 public:
  explicit PixelWriter(const FrameBufferConfig& config) : config_{config} {}
  virtual void Write(int x, int y, const PixelColor& color) = 0;
  // glyph は 1 行 cells バイト(8*cells 幅)・16 行の 1bpp ビットマップ。1 が fg、0 が bg
  virtual void DrawGlyph(int x, int y, const uint8_t* glyph, int cells,
                         const PixelColor& fg, const PixelColor& bg) {
    for (int dy = 0; dy < 16; ++dy) {
      for (int dx = 0; dx < 8 * cells; ++dx) {
        Write(x + dx, y + dy,
              ((glyph[dy * cells + dx / 8] << (dx % 8)) & 0x80u) ? fg : bg);
      }
    }
  }

 protected:
  uint8_t* PixelAt(int x, int y) {
    return config_.frame_buffer + 4 * (config_.pixels_per_scan_line * y + x);
  }

 private:
  const FrameBufferConfig& config_;
};

template <bool kRgb>
class PackedPixelWriter : public PixelWriter {
 public:
  using PixelWriter::PixelWriter;

  void Write(int x, int y, const PixelColor& color) override {
    *reinterpret_cast<uint32_t*>(PixelAt(x, y)) = Pack(color);
  }

  void DrawGlyph(int x, int y, const uint8_t* glyph, int cells,
                 const PixelColor& fg, const PixelColor& bg) override {
    const uint32_t colors[2] = {Pack(bg), Pack(fg)};
    for (int dy = 0; dy < 16; ++dy) {
      uint32_t* row = reinterpret_cast<uint32_t*>(PixelAt(x, y + dy));
      for (int dx = 0; dx < 8 * cells; ++dx) {
        row[dx] = colors[(glyph[dy * cells + dx / 8] >> (7 - dx % 8)) & 1];
      }
    }
  }

 private:
  static uint32_t Pack(const PixelColor& c) {
    return kRgb ? c.r | c.g << 8 | c.b << 16 : c.b | c.g << 8 | c.r << 16;
  }
};

using RGBResv8BitPerColorPixelWriter = PackedPixelWriter<true>;
using BGRResv8BitPerColorPixelWriter = PackedPixelWriter<false>;
