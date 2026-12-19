#pragma once

#include <cstdint>

#include "graphics/frame_buffer_config.hpp"
#include "graphics/rect.hpp"

// 物理連続ページ上の32bppバッファ。画素はフレームバッファと同じ並びで持つ
class PixelBuffer {
 public:
  PixelBuffer() = default;
  ~PixelBuffer() { Release(); }
  PixelBuffer(const PixelBuffer&) = delete;
  PixelBuffer& operator=(const PixelBuffer&) = delete;

  bool Allocate(int width, int stride, int height, PixelFormat format);
  void Release();

  int width() const { return width_; }
  int height() const { return height_; }
  int stride() const { return stride_; }
  uint32_t* pixels() const { return pixels_; }
  uint32_t* RowAt(int x, int y) const { return pixels_ + y * stride_ + x; }
  FrameBufferConfig Config() const;
  void Fill(const Rect& r, uint32_t pixel);

 private:
  uint32_t* pixels_ = nullptr;
  unsigned long long phys_ = 0;
  unsigned long long pages_ = 0;
  int width_ = 0;
  int height_ = 0;
  int stride_ = 0;
  PixelFormat format_ = kPixelBGRResv8BitPerColor;
};

void CopyPixels(uint32_t* dst, const uint32_t* src, int count);
