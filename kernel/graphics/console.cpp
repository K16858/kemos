#include "graphics/console.hpp"

#include "cpu/interrupt_guard.hpp"
#include "drivers/serial.hpp"
#include "graphics/font.hpp"

Console::Console(PixelWriter& writer, const PixelColor& fg_color,
                 const PixelColor& bg_color)
    : writer_{writer},
      fg_color_{fg_color},
      bg_color_{bg_color},
      cursor_row_{0},
      cursor_column_{0},
      cursor_visible_{false},
      update_hook_{nullptr} {
  for (int row = 0; row < kRows; ++row) {
    for (int col = 0; col < kColumns + 1; ++col) {
      buffer_[row][col] = 0;
    }
  }
}

void Console::PutString(const char* s) {
  InterruptGuard guard;
  HideCursor();
  while (*s) {
    if (*s == '\n') {
      SerialPutChar('\r');
      SerialPutChar('\n');
      NewLine();
    } else if (*s == '\b') {
      SerialPutChar('\b');
      SerialPutChar(' ');
      SerialPutChar('\b');
      Backspace();
    } else {
      SerialPutChar(*s);
      WriteAscii(writer_, 8 * cursor_column_, 16 * cursor_row_, *s, fg_color_);
      buffer_[cursor_row_][cursor_column_] = *s;
      if (++cursor_column_ == kColumns) {
        NewLine();
      }
    }
    ++s;
  }
  NotifyUpdate();
}

void Console::DrawCursorGlyph(bool show) {
  if (cursor_column_ >= kColumns) {
    return;
  }
  const PixelColor& color = show ? fg_color_ : bg_color_;
  WriteAscii(writer_, 8 * cursor_column_, 16 * cursor_row_, '_', color);
}

void Console::HideCursor() {
  if (!cursor_visible_) {
    return;
  }
  DrawCursorGlyph(false);
  cursor_visible_ = false;
}

void Console::BlinkCursor() {
  InterruptGuard guard;
  cursor_visible_ = !cursor_visible_;
  DrawCursorGlyph(cursor_visible_);
  NotifyUpdate();
}

void Console::Backspace() {
  HideCursor();
  if (cursor_column_ == 0) {
    return;
  }
  --cursor_column_;
  for (int dy = 0; dy < 16; ++dy) {
    for (int dx = 0; dx < 8; ++dx) {
      writer_.Write(8 * cursor_column_ + dx, 16 * cursor_row_ + dy, bg_color_);
    }
  }
  buffer_[cursor_row_][cursor_column_] = 0;
}

void Console::Clear() {
  InterruptGuard guard;
  for (const char* s = "\x1b[2J\x1b[H"; *s; ++s) {
    SerialPutChar(*s);
  }
  cursor_visible_ = false;
  for (int y = 0; y < 16 * kRows; ++y) {
    for (int x = 0; x < 8 * kColumns; ++x) {
      writer_.Write(x, y, bg_color_);
    }
  }
  cursor_row_ = 0;
  cursor_column_ = 0;
  for (int row = 0; row < kRows; ++row) {
    for (int col = 0; col < kColumns + 1; ++col) {
      buffer_[row][col] = 0;
    }
  }
  NotifyUpdate();
}

void Console::Repaint() {
  InterruptGuard guard;
  cursor_visible_ = false;
  for (int y = 0; y < 16 * kRows; ++y) {
    for (int x = 0; x < 8 * kColumns; ++x) {
      writer_.Write(x, y, bg_color_);
    }
  }
  for (int row = 0; row < kRows; ++row) {
    WriteString(writer_, 0, 16 * row, buffer_[row], fg_color_);
  }
  NotifyUpdate();
}

void Console::NewLine() {
  HideCursor();
  cursor_column_ = 0;
  if (cursor_row_ < kRows - 1) {
    ++cursor_row_;
    return;
  }

  for (int row = 0; row < kRows - 1; ++row) {
    for (int col = 0; col < kColumns + 1; ++col) {
      buffer_[row][col] = buffer_[row + 1][col];
    }
  }
  for (int col = 0; col < kColumns + 1; ++col) {
    buffer_[kRows - 1][col] = 0;
  }
  Repaint();
}

void Console::NotifyUpdate() {
  if (update_hook_ != nullptr) {
    update_hook_();
  }
}
