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

void ScreenBlit(const PixelBuffer& src, const Rect& r) {
  const Rect clipped = Intersect(
      r, {0, 0, static_cast<int>(g_config.horizontal_resolution),
          static_cast<int>(g_config.vertical_resolution)});
  uint32_t* fb = reinterpret_cast<uint32_t*>(g_config.frame_buffer);
  for (int y = clipped.y; y < clipped.y + clipped.h; ++y) {
    CopyPixels(fb + static_cast<size_t>(y) * g_config.pixels_per_scan_line +
                   clipped.x,
               src.RowAt(clipped.x, y), clipped.w);
  }
}
