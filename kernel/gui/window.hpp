#pragma once

#include "graphics/graphics.hpp"
#include "graphics/pixel_buffer.hpp"
#include "graphics/rect.hpp"
#include "graphics/screen.hpp"

constexpr int kTitleBarHeight = 20;

struct Window {
  // x,y はタイトルバーを含む外枠の左上。w,h がクライアント領域の大きさ
  int x, y;
  int w, h;
  const char* title;
  PixelBuffer buffer;
  FrameBufferConfig config;
  // クライアント座標の未反映領域。書き込み側はコンソールと同じく割り込み禁止で更新する
  Rect dirty;
  void (*on_key)(char);

  Rect Outer() const { return {x, y, w, h + kTitleBarHeight}; }
  Rect TitleBar() const { return {x, y, w, kTitleBarHeight}; }
  Rect Client() const { return {x, y + kTitleBarHeight, w, h}; }
  void AddDamage(const Rect& r) { dirty = Union(dirty, r); }
  Rect TakeDamage() {
    const Rect r = dirty;
    dirty = {0, 0, 0, 0};
    return r;
  }
};

class WindowWriter final : public PixelWriter {
 public:
  explicit WindowWriter(Window& window)
      : PixelWriter(window.config), window_(window) {}

  void Write(int x, int y, const PixelColor& color) override {
    if (x < 0 || y < 0 || x >= window_.w || y >= window_.h) {
      return;
    }
    *window_.buffer.RowAt(x, y) = PackColor(window_.config.pixel_format, color);
    window_.AddDamage({x, y, 1, 1});
  }

 private:
  Window& window_;
};
