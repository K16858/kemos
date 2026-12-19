#include "graphics/pixel_buffer.hpp"

#include "memory/frame.hpp"
#include "memory/memory.hpp"

void CopyPixels(uint32_t* dst, const uint32_t* src, int count) {
  __asm__ volatile("rep movsl"
                   : "+D"(dst), "+S"(src), "+c"(count)
                   :
                   : "memory");
}

bool PixelBuffer::Allocate(int width, int stride, int height,
                           PixelFormat format) {
  const unsigned long long bytes =
      static_cast<unsigned long long>(stride) * height * 4;
  const unsigned long long pages = (bytes + kPageSize - 1) / kPageSize;
  const unsigned long long phys = AllocPages(pages);
  if (phys == 0) {
    return false;
  }
  phys_ = phys;
  pages_ = pages;
  pixels_ = static_cast<uint32_t*>(PhysToVirt(phys));
  width_ = width;
  height_ = height;
  stride_ = stride;
  format_ = format;
  return true;
}

void PixelBuffer::Release() {
  for (unsigned long long i = 0; i < pages_; ++i) {
    FreePage(phys_ + i * kPageSize);
  }
  pixels_ = nullptr;
  pages_ = 0;
}

FrameBufferConfig PixelBuffer::Config() const {
  return {reinterpret_cast<uint8_t*>(pixels_), static_cast<uint32_t>(stride_),
          static_cast<uint32_t>(width_), static_cast<uint32_t>(height_),
          format_};
}

void PixelBuffer::Fill(const Rect& r, uint32_t pixel) {
  for (int y = r.y; y < r.y + r.h; ++y) {
    uint32_t* dst = RowAt(r.x, y);
    int count = r.w;
    __asm__ volatile("rep stosl" : "+D"(dst), "+c"(count) : "a"(pixel) : "memory");
  }
}
