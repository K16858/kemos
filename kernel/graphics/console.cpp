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
      cursor_enabled_{true},
      reverse_{false},
      esc_state_{EscState::kPlain},
      param_count_{0},
      params_{0, 0},
      csi_private_{false},
      update_hook_{nullptr} {
  for (int row = 0; row < kRows; ++row) {
    for (int col = 0; col < kColumns + 1; ++col) {
      buffer_[row][col] = 0;
    }
    for (int col = 0; col < kColumns; ++col) {
      reverse_cells_[row][col] = false;
    }
  }
}

void Console::ResetTerminal() {
  InterruptGuard guard;
  esc_state_ = EscState::kPlain;
  reverse_ = false;
  cursor_enabled_ = true;
}

void Console::PutString(const char* s) {
  InterruptGuard guard;
  HideCursor();
  for (; *s; ++s) {
    if (esc_state_ != EscState::kPlain || *s == '\x1b') {
      SerialPutChar(*s);
      PutEscapeChar(*s);
    } else if (*s == '\n') {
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
      buffer_[cursor_row_][cursor_column_] = *s;
      reverse_cells_[cursor_row_][cursor_column_] = reverse_;
      DrawCell(cursor_row_, cursor_column_);
      if (++cursor_column_ == kColumns) {
        NewLine();
      }
    }
  }
  NotifyUpdate();
}

void Console::PutEscapeChar(char c) {
  if (esc_state_ == EscState::kPlain) {
    esc_state_ = EscState::kEsc;
  } else if (esc_state_ == EscState::kEsc) {
    esc_state_ = c == '[' ? EscState::kCsi : EscState::kPlain;
    param_count_ = 0;
    params_[0] = params_[1] = 0;
    csi_private_ = false;
  } else if (c >= '0' && c <= '9') {
    if (params_[param_count_] < 10000) {
      params_[param_count_] = params_[param_count_] * 10 + (c - '0');
    }
  } else if (c == ';') {
    if (param_count_ < 1) {
      ++param_count_;
    }
  } else if (c == '?') {
    csi_private_ = true;
  } else {
    esc_state_ = EscState::kPlain;
    ExecuteCsi(c);
  }
}

void Console::ExecuteCsi(char final) {
  switch (final) {
    case 'H':
    case 'f': {
      const int row = params_[0] > 0 ? params_[0] - 1 : 0;
      const int col = params_[1] > 0 ? params_[1] - 1 : 0;
      cursor_row_ = row < kRows ? row : kRows - 1;
      cursor_column_ = col < kColumns ? col : kColumns - 1;
      break;
    }
    case 'J': {
      const int mode = params_[0];
      if (mode > 2) {
        break;
      }
      const int first = mode == 0 ? cursor_row_ : 0;
      const int last = mode == 1 ? cursor_row_ : kRows - 1;
      for (int row = first; row <= last; ++row) {
        ClearCells(row, mode == 0 && row == cursor_row_ ? cursor_column_ : 0,
                   mode == 1 && row == cursor_row_ ? cursor_column_ + 1
                                                   : kColumns);
      }
      break;
    }
    case 'K': {
      const int mode = params_[0];
      if (mode <= 2) {
        ClearCells(cursor_row_, mode == 0 ? cursor_column_ : 0,
                   mode == 1 ? cursor_column_ + 1 : kColumns);
      }
      break;
    }
    case 'm':
      for (int i = 0; i <= param_count_; ++i) {
        if (params_[i] == 7) {
          reverse_ = true;
        } else if (params_[i] == 0 || params_[i] == 27) {
          reverse_ = false;
        }
      }
      break;
    case 'h':
    case 'l':
      if (csi_private_ && params_[0] == 25) {
        cursor_enabled_ = final == 'h';
      }
      break;
  }
}

void Console::ClearCells(int row, int from, int to) {
  for (int col = from; col < to; ++col) {
    buffer_[row][col] = 0;
    reverse_cells_[row][col] = false;
    DrawCell(row, col);
  }
}

void Console::DrawCell(int row, int col) {
  const bool reverse = reverse_cells_[row][col];
  const PixelColor& bg = reverse ? fg_color_ : bg_color_;
  const PixelColor& fg = reverse ? bg_color_ : fg_color_;
  for (int dy = 0; dy < 16; ++dy) {
    for (int dx = 0; dx < 8; ++dx) {
      writer_.Write(8 * col + dx, 16 * row + dy, bg);
    }
  }
  if (buffer_[row][col] != 0) {
    WriteAscii(writer_, 8 * col, 16 * row, buffer_[row][col], fg);
  }
}

void Console::DrawCursorGlyph(bool show) {
  if (show) {
    const PixelColor& color =
        reverse_cells_[cursor_row_][cursor_column_] ? bg_color_ : fg_color_;
    WriteAscii(writer_, 8 * cursor_column_, 16 * cursor_row_, '_', color);
  } else {
    DrawCell(cursor_row_, cursor_column_);
  }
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
  if (!cursor_enabled_) {
    return;
  }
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
  ClearCells(cursor_row_, cursor_column_, cursor_column_ + 1);
}

void Console::Clear() {
  InterruptGuard guard;
  for (const char* s = "\x1b[2J\x1b[H"; *s; ++s) {
    SerialPutChar(*s);
  }
  cursor_visible_ = false;
  cursor_row_ = 0;
  cursor_column_ = 0;
  for (int row = 0; row < kRows; ++row) {
    ClearCells(row, 0, kColumns);
  }
  NotifyUpdate();
}

void Console::Repaint() {
  InterruptGuard guard;
  cursor_visible_ = false;
  for (int row = 0; row < kRows; ++row) {
    for (int col = 0; col < kColumns; ++col) {
      DrawCell(row, col);
    }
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
    for (int col = 0; col < kColumns; ++col) {
      buffer_[row][col] = buffer_[row + 1][col];
      reverse_cells_[row][col] = reverse_cells_[row + 1][col];
    }
  }
  for (int col = 0; col < kColumns; ++col) {
    buffer_[kRows - 1][col] = 0;
    reverse_cells_[kRows - 1][col] = false;
  }
  Repaint();
}

void Console::NotifyUpdate() {
  if (update_hook_ != nullptr) {
    update_hook_();
  }
}
