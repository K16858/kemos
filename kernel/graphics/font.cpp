#include "graphics/font.hpp"

#include <cstdint>

extern const uint8_t terminus_font[256 * 16];
extern const uint8_t unifont_table[];

namespace {

struct Run {
  uint16_t first;
  uint16_t last;
  uint16_t cells;
  uint16_t pad;
  uint32_t offset;
};

constexpr uint8_t kBoxNarrow[16] = {0x00, 0x00, 0x7e, 0x42, 0x42, 0x42, 0x42, 0x42,
                                    0x42, 0x42, 0x42, 0x42, 0x42, 0x7e, 0x00, 0x00};
constexpr uint8_t kBoxWide[32] = {
    0x00, 0x00, 0x00, 0x00, 0x3f, 0xfc, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04,
    0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x3f, 0xfc, 0x00, 0x00, 0x00, 0x00};

bool IsWideWithoutGlyph(char32_t cp) {
  return (cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x3400 && cp <= 0x4dbf) ||
         (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0x1f300 && cp <= 0x1faff) ||
         (cp >= 0x20000 && cp <= 0x3fffd);
}

}  // namespace

Glyph LookupGlyph(char32_t cp) {
  if (cp < 256) {
    return {terminus_font + 16 * cp, 1};
  }
  const uint32_t run_count = *reinterpret_cast<const uint32_t*>(unifont_table);
  const Run* runs = reinterpret_cast<const Run*>(unifont_table + 4);
  const uint8_t* bitmaps = unifont_table + 4 + sizeof(Run) * run_count;
  uint32_t lo = 0;
  uint32_t hi = run_count;
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    const Run& run = runs[mid];
    if (cp < run.first) {
      hi = mid;
    } else if (cp > run.last) {
      lo = mid + 1;
    } else {
      return {bitmaps + run.offset + (cp - run.first) * 16 * run.cells,
              run.cells};
    }
  }
  return IsWideWithoutGlyph(cp) ? Glyph{kBoxWide, 2} : Glyph{kBoxNarrow, 1};
}

static void WritePixel(const FrameBufferConfig& config, int x, int y,
                       const PixelColor& color) {
  const int pixel_position = config.pixels_per_scan_line * y + x;
  uint8_t* pixel = &config.frame_buffer[pixel_position * 4];
  if (config.pixel_format == kPixelRGBResv8BitPerColor) {
    pixel[0] = color.r;
    pixel[1] = color.g;
    pixel[2] = color.b;
  } else if (config.pixel_format == kPixelBGRResv8BitPerColor) {
    pixel[0] = color.b;
    pixel[1] = color.g;
    pixel[2] = color.r;
  }
}

template <typename Draw>
static void DrawAscii(int x, int y, char c, Draw draw) {
  const uint8_t* font = LookupGlyph(static_cast<unsigned char>(c)).bitmap;
  for (int dy = 0; dy < 16; ++dy) {
    for (int dx = 0; dx < 8; ++dx) {
      if ((font[dy] << dx) & 0x80u) {
        draw(x + dx, y + dy);
      }
    }
  }
}

void WriteAscii(const FrameBufferConfig& config, int x, int y, char c,
                const PixelColor& color) {
  DrawAscii(x, y, c, [&](int px, int py) { WritePixel(config, px, py, color); });
}

void WriteAscii(PixelWriter& writer, int x, int y, char c,
                const PixelColor& color) {
  DrawAscii(x, y, c, [&](int px, int py) { writer.Write(px, py, color); });
}

void WriteString(const FrameBufferConfig& config, int x, int y, const char* s,
                 const PixelColor& color) {
  for (int i = 0; s[i] != '\0'; i++) {
    WriteAscii(config, x + 8 * i, y, s[i], color);
  }
}

void WriteString(PixelWriter& writer, int x, int y, const char* s,
                 const PixelColor& color) {
  for (int i = 0; s[i] != '\0'; i++) {
    WriteAscii(writer, x + 8 * i, y, s[i], color);
  }
}
