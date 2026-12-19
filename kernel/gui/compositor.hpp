#pragma once

#include "gui/window.hpp"

// ウィンドウを奥から手前の順に並べ、損傷領域だけ背面バッファへ合成して画面へ転送する
class Compositor {
 public:
  static constexpr int kMaxWindows = 8;

  bool Initialize();
  void Shutdown();

  Window* CreateWindow(int x, int y, int w, int h, const char* title);
  void DestroyWindow(Window* window);

  void Damage(const Rect& r) { damage_ = Union(damage_, r); }
  // 各ウィンドウの未反映領域を取り込み、損傷領域を合成して画面へ転送する
  void Flush();

  // 最前面の外枠が(x,y)を含むウィンドウ
  Window* WindowAt(int x, int y) const;
  void Focus(Window* window);
  void MoveWindow(Window* window, int x, int y);
  void MoveCursor(int x, int y);

  Window* focused() const { return focused_; }
  int window_count() const { return count_; }

 private:
  void DrawWindow(const Window& window, const Rect& clip, bool focused);
  void DrawCursor(const Rect& clip);

  PixelBuffer back_;
  FrameBufferConfig back_config_;
  Window* windows_[kMaxWindows];
  int count_ = 0;
  Window* focused_ = nullptr;
  Rect damage_ = {0, 0, 0, 0};
  int cursor_x_ = 0;
  int cursor_y_ = 0;
};
