#include "gui/compositor.hpp"

#include "cpu/interrupt_guard.hpp"
#include "graphics/font.hpp"

namespace {

constexpr PixelColor kDesktop{0x2b, 0x5a, 0x7a};
constexpr PixelColor kTitleFocused{0x1e, 0x50, 0xa0};
constexpr PixelColor kTitleIdle{0x60, 0x60, 0x60};
constexpr PixelColor kTitleText{0xff, 0xff, 0xff};
constexpr PixelColor kBorder{0xc8, 0xc8, 0xc8};

constexpr int kCursorWidth = 12;
constexpr int kCursorHeight = 19;
// X: 黒, .: 白
constexpr const char* kCursorSprite[kCursorHeight] = {
    "X           ", "XX          ", "X.X         ", "X..X        ",
    "X...X       ", "X....X      ", "X.....X     ", "X......X    ",
    "X.......X   ", "X........X  ", "X.....XXXXX ", "X..X..X     ",
    "X.X X..X    ", "XX  X..X    ", "X    X..X   ", "     X..X   ",
    "      X..X  ", "      X..X  ", "       XX   ",
};

class ClipWriter : public PixelWriter {
 public:
  ClipWriter(const FrameBufferConfig& config, PixelBuffer& buffer,
             const Rect& clip)
      : PixelWriter(config),
        buffer_(buffer),
        clip_(clip),
        config_format_(config.pixel_format) {}

  void Write(int x, int y, const PixelColor& color) override {
    if (clip_.Contains(x, y)) {
      *buffer_.RowAt(x, y) = PackColor(config_format_, color);
    }
  }

 private:
  PixelBuffer& buffer_;
  Rect clip_;
  PixelFormat config_format_;
};

Rect CursorRect(int x, int y) { return {x, y, kCursorWidth, kCursorHeight}; }

}  // namespace

bool Compositor::Initialize() {
  const FrameBufferConfig& screen = ScreenConfig();
  if (!back_.Allocate(screen.horizontal_resolution,
                      screen.pixels_per_scan_line, screen.vertical_resolution,
                      screen.pixel_format)) {
    return false;
  }
  back_config_ = back_.Config();
  count_ = 0;
  focused_ = nullptr;
  Damage({0, 0, static_cast<int>(screen.horizontal_resolution),
          static_cast<int>(screen.vertical_resolution)});
  return true;
}

void Compositor::Shutdown() {
  while (count_ > 0) {
    DestroyWindow(windows_[count_ - 1]);
  }
  back_.Release();
}

Window* Compositor::CreateWindow(int x, int y, int w, int h,
                                 const char* title) {
  if (count_ == kMaxWindows) {
    return nullptr;
  }
  Window* window = new Window{};
  if (window == nullptr ||
      !window->buffer.Allocate(w, w, h, ScreenConfig().pixel_format)) {
    delete window;
    return nullptr;
  }
  window->x = x;
  window->y = y;
  window->w = w;
  window->h = h;
  window->title = title;
  window->config = window->buffer.Config();
  window->buffer.Fill({0, 0, w, h}, 0);
  window->dirty = {0, 0, w, h};
  windows_[count_++] = window;
  focused_ = window;
  Damage(window->Outer());
  return window;
}

void Compositor::DestroyWindow(Window* window) {
  int i = 0;
  while (windows_[i] != window) {
    ++i;
  }
  for (; i + 1 < count_; ++i) {
    windows_[i] = windows_[i + 1];
  }
  --count_;
  Damage(window->Outer());
  if (focused_ == window) {
    focused_ = count_ > 0 ? windows_[count_ - 1] : nullptr;
  }
  delete window;
}

Window* Compositor::WindowAt(int x, int y) const {
  for (int i = count_ - 1; i >= 0; --i) {
    if (windows_[i]->Outer().Contains(x, y)) {
      return windows_[i];
    }
  }
  return nullptr;
}

void Compositor::Focus(Window* window) {
  if (focused_ != nullptr) {
    Damage(focused_->Outer());
  }
  int i = 0;
  while (windows_[i] != window) {
    ++i;
  }
  for (; i + 1 < count_; ++i) {
    windows_[i] = windows_[i + 1];
  }
  windows_[count_ - 1] = window;
  focused_ = window;
  Damage(window->Outer());
}

void Compositor::MoveWindow(Window* window, int x, int y) {
  const int max_x = static_cast<int>(ScreenConfig().horizontal_resolution) - 40;
  const int max_y = static_cast<int>(ScreenConfig().vertical_resolution) -
                    kTitleBarHeight;
  x = x < 40 - window->w ? 40 - window->w : (x > max_x ? max_x : x);
  y = y < 0 ? 0 : (y > max_y ? max_y : y);
  if (x == window->x && y == window->y) {
    return;
  }
  Damage(window->Outer());
  window->x = x;
  window->y = y;
  Damage(window->Outer());
}

void Compositor::MoveCursor(int x, int y) {
  Damage(CursorRect(cursor_x_, cursor_y_));
  cursor_x_ = x;
  cursor_y_ = y;
  Damage(CursorRect(x, y));
}

void Compositor::Flush() {
  for (int i = 0; i < count_; ++i) {
    Window* window = windows_[i];
    Rect dirty;
    {
      InterruptGuard guard;
      dirty = window->TakeDamage();
    }
    if (!dirty.Empty()) {
      const Rect client = window->Client();
      Damage({client.x + dirty.x, client.y + dirty.y, dirty.w, dirty.h});
    }
  }
  const Rect r = Intersect(
      damage_, {0, 0, static_cast<int>(ScreenConfig().horizontal_resolution),
                static_cast<int>(ScreenConfig().vertical_resolution)});
  damage_ = {0, 0, 0, 0};
  if (r.Empty()) {
    return;
  }
  back_.Fill(r, PackColor(back_config_.pixel_format, kDesktop));
  for (int i = 0; i < count_; ++i) {
    DrawWindow(*windows_[i], r, windows_[i] == focused_);
  }
  DrawCursor(r);
  ScreenBlit(back_, r);
}

void Compositor::DrawWindow(const Window& window, const Rect& clip,
                            bool focused) {
  const Rect outer = Intersect(window.Outer(), clip);
  if (outer.Empty()) {
    return;
  }
  const Rect title = Intersect(window.TitleBar(), clip);
  back_.Fill(title, PackColor(back_config_.pixel_format,
                              focused ? kTitleFocused : kTitleIdle));
  ClipWriter writer(back_config_, back_, title);
  WriteString(writer, window.x + 6, window.y + 2, window.title, kTitleText);

  const Rect client = Intersect(window.Client(), clip);
  for (int y = client.y; y < client.y + client.h; ++y) {
    CopyPixels(back_.RowAt(client.x, y),
               window.buffer.RowAt(client.x - window.x,
                                   y - window.y - kTitleBarHeight),
               client.w);
  }

  const uint32_t border = PackColor(back_config_.pixel_format, kBorder);
  const Rect full = window.Outer();
  back_.Fill(Intersect({full.x, full.y, full.w, 1}, clip), border);
  back_.Fill(Intersect({full.x, full.y + full.h - 1, full.w, 1}, clip), border);
  back_.Fill(Intersect({full.x, full.y, 1, full.h}, clip), border);
  back_.Fill(Intersect({full.x + full.w - 1, full.y, 1, full.h}, clip), border);
}

void Compositor::DrawCursor(const Rect& clip) {
  const uint32_t black = PackColor(back_config_.pixel_format, {0, 0, 0});
  const uint32_t white = PackColor(back_config_.pixel_format, {255, 255, 255});
  for (int dy = 0; dy < kCursorHeight; ++dy) {
    for (int dx = 0; dx < kCursorWidth; ++dx) {
      const char c = kCursorSprite[dy][dx];
      const int x = cursor_x_ + dx;
      const int y = cursor_y_ + dy;
      if (c != ' ' && clip.Contains(x, y)) {
        *back_.RowAt(x, y) = c == 'X' ? black : white;
      }
    }
  }
}
