#include "graphics/screen.hpp"

#include <cstddef>

namespace {

FrameBufferConfig g_config;

}  // namespace

void InitializeScreen(const FrameBufferConfig& config) {
  g_config = config;
}

const FrameBufferConfig& ScreenConfig() {
  return g_config;
}

uint32_t PackColor(PixelFormat format, const PixelColor& color) {
  if (format == kPixelRGBResv8BitPerColor) {
    return color.r | (static_cast<uint32_t>(color.g) << 8) |
           (static_cast<uint32_t>(color.b) << 16);
  }
  return color.b | (static_cast<uint32_t>(color.g) << 8) |
         (static_cast<uint32_t>(color.r) << 16);
}

void ScreenFill(uint32_t pixel) {
  uint32_t* dst = reinterpret_cast<uint32_t*>(g_config.frame_buffer);
  size_t count =
      static_cast<size_t>(g_config.pixels_per_scan_line) *
      g_config.vertical_resolution;
  __asm__ volatile("rep stosl" : "+D"(dst), "+c"(count) : "a"(pixel) : "memory");
}
