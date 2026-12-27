#include "graphics/console.hpp"

#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "drivers/serial.hpp"
#include "graphics/font.hpp"
#include "memory/heap.hpp"

namespace {

constexpr size_t kTxChunk = 128;

}  // namespace

Console::Console(PixelWriter& writer, const PixelColor& fg_color,
                 const PixelColor& bg_color, int columns, int rows)
    : writer_{writer},
      fg_color_{fg_color},
      bg_color_{bg_color},
      columns_{columns},
      rows_{rows},
      cursor_row_{0},
      cursor_column_{0},
      cursor_visible_{false},
      cursor_enabled_{true},
      reverse_{false},
      esc_state_{EscState::kPlain},
      param_count_{0},
      params_{0, 0},
      csi_private_{false},
      update_hook_{nullptr},
      cells_{nullptr},
      history_start_{0},
      history_count_{0},
      view_offset_{0},
      preedit_{},
      popup_{},
      status_{},
      spans_{},
      span_count_{0} {
  const size_t screen = static_cast<size_t>(rows) * columns;
  const size_t history = static_cast<size_t>(kHistoryLines) * columns;
  const size_t bytes = (screen + history) * (sizeof(char32_t) + sizeof(bool)) +
                       2 * rows * sizeof(int);
  cells_ = static_cast<char32_t*>(KMalloc(bytes));
  if (cells_ == nullptr) {
    return;
  }
  memset(cells_, 0, bytes);
  history_ = cells_ + screen;
  dirty_from_ = reinterpret_cast<int*>(history_ + history);
  dirty_to_ = dirty_from_ + rows;
  reverse_cells_ = reinterpret_cast<bool*>(dirty_to_ + rows);
  history_reverse_ = reverse_cells_ + screen;
  for (int row = 0; row < rows; ++row) {
    dirty_from_[row] = columns;
  }
}

Console::~Console() {
  KFree(cells_);
}

void Console::ResetTerminal() {
  InterruptGuard guard;
  esc_state_ = EscState::kPlain;
  reverse_ = false;
  cursor_enabled_ = true;
}

void Console::PutString(const char* s) {
  PutString(s, strlen(s));
}

void Console::PutString(const char* s, size_t n) {
  InterruptGuard guard;
  SnapToBottom();
  HideCursor();
  char tx[kTxChunk + 8];
  size_t tx_len = 0;
  for (const char* end = s + n; s != end; ++s) {
    if (esc_state_ != EscState::kPlain) {
      tx[tx_len++] = *s;
      PutEscapeChar(*s);
    } else {
      if (*s == '\n') {
        tx[tx_len++] = '\r';
        tx[tx_len++] = '\n';
      } else if (*s == '\b') {
        const bool wide = cursor_column_ > 0 &&
                          Line(cursor_row_)[cursor_column_ - 1] == kWideTail;
        memcpy(tx + tx_len, wide ? "\b\b  \b\b" : "\b \b", wide ? 6 : 3);
        tx_len += wide ? 6 : 3;
      } else {
        tx[tx_len++] = *s;
      }
      char32_t cps[2];
      const int count = decoder_.Feed(static_cast<uint8_t>(*s), cps);
      for (int i = 0; i < count; ++i) {
        PutCodePoint(cps[i]);
      }
    }
    if (tx_len >= kTxChunk) {
      SerialMirror(tx, tx_len);
      tx_len = 0;
    }
  }
  SerialMirror(tx, tx_len);
  Flush();
}

void Console::PutCodePoint(char32_t cp) {
  if (cp == '\x1b') {
    PutEscapeChar('\x1b');
  } else if (cp == '\n') {
    NewLine();
  } else if (cp == '\b') {
    Backspace();
  } else {
    const int cells = LookupGlyph(cp).cells;
    if (cursor_column_ + cells > columns_) {
      NewLine();
    }
    ClearCells(cursor_row_, cursor_column_, cursor_column_ + cells);
    for (int i = 0; i < cells; ++i) {
      Line(cursor_row_)[cursor_column_ + i] = i == 0 ? cp : kWideTail;
      ReverseLine(cursor_row_)[cursor_column_ + i] = reverse_;
    }
    cursor_column_ += cells;
    if (cursor_column_ == columns_) {
      NewLine();
    }
  }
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
      cursor_row_ = row < rows_ ? row : rows_ - 1;
      cursor_column_ = col < columns_ ? col : columns_ - 1;
      break;
    }
    case 'J': {
      const int mode = params_[0];
      if (mode > 2) {
        break;
      }
      const int first = mode == 0 ? cursor_row_ : 0;
      const int last = mode == 1 ? cursor_row_ : rows_ - 1;
      for (int row = first; row <= last; ++row) {
        ClearCells(row, mode == 0 && row == cursor_row_ ? cursor_column_ : 0,
                   mode == 1 && row == cursor_row_ ? cursor_column_ + 1
                                                   : columns_);
      }
      break;
    }
    case 'K': {
      const int mode = params_[0];
      if (mode <= 2) {
        ClearCells(cursor_row_, mode == 0 ? cursor_column_ : 0,
                   mode == 1 ? cursor_column_ + 1 : columns_);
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
    case 'C':
    case 'D': {
      const int n = params_[0] > 0 ? params_[0] : 1;
      const int col = final == 'C' ? cursor_column_ + n : cursor_column_ - n;
      cursor_column_ = col < 0 ? 0 : col >= columns_ ? columns_ - 1 : col;
      break;
    }
    case 'h':
    case 'l':
      if (csi_private_ && params_[0] == 25) {
        cursor_enabled_ = final == 'h';
      }
      break;
  }
}

void Console::ClearCells(int row, int from, int to) {
  if (from > 0 && Line(row)[from] == kWideTail) {
    --from;
  }
  if (to < columns_ && Line(row)[to] == kWideTail) {
    ++to;
  }
  for (int col = from; col < to; ++col) {
    Line(row)[col] = 0;
    ReverseLine(row)[col] = false;
  }
  MarkDirty(row, from, to);
}

void Console::RowSource(int row, const char32_t** text,
                        const bool** reverse) const {
  const int line = history_count_ - view_offset_ + row;
  if (line < history_count_) {
    const int slot = (history_start_ + line) % kHistoryLines;
    *text = history_ + slot * columns_;
    *reverse = history_reverse_ + slot * columns_;
  } else {
    *text = Line(line - history_count_);
    *reverse = ReverseLine(line - history_count_);
  }
}

void Console::DrawCell(int row, int col) {
  static const uint8_t kBlank[16] = {};
  const char32_t* text;
  const bool* reverses;
  RowSource(row, &text, &reverses);
  if (text[col] == kWideTail) {
    --col;
  }
  const bool reverse = reverses[col];
  const char32_t c = text[col];
  const Glyph glyph = c != 0 ? LookupGlyph(c) : Glyph{kBlank, 1};
  writer_.DrawGlyph(8 * col, 16 * row, glyph.bitmap, glyph.cells,
                    reverse ? bg_color_ : fg_color_,
                    reverse ? fg_color_ : bg_color_);
}

void Console::DrawCursorGlyph(bool show) {
  if (show) {
    const PixelColor& color =
        ReverseLine(cursor_row_)[cursor_column_] ? bg_color_ : fg_color_;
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
  if (!cursor_enabled_ || view_offset_ != 0 || preedit_[0] != '\0') {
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
  if (Line(cursor_row_)[cursor_column_] == kWideTail) {
    --cursor_column_;
  }
  ClearCells(cursor_row_, cursor_column_, cursor_column_ + 1);
}

void Console::Clear() {
  InterruptGuard guard;
  SnapToBottom();
  SerialMirror("\x1b[2J\x1b[H", 7);
  cursor_visible_ = false;
  cursor_row_ = 0;
  cursor_column_ = 0;
  for (int row = 0; row < rows_; ++row) {
    ClearCells(row, 0, columns_);
  }
  Flush();
}

void Console::Repaint() {
  InterruptGuard guard;
  cursor_visible_ = false;
  MarkAllDirty();
  Flush();
}

void Console::MarkDirty(int row, int from, int to) {
  dirty_from_[row] = from < dirty_from_[row] ? from : dirty_from_[row];
  dirty_to_[row] = to > dirty_to_[row] ? to : dirty_to_[row];
}

void Console::MarkAllDirty() {
  for (int row = 0; row < rows_; ++row) {
    MarkDirty(row, 0, columns_);
  }
}

void Console::Flush() {
  for (int i = 0; i < span_count_; ++i) {
    MarkDirty(spans_[i].row, spans_[i].from, spans_[i].to);
  }
  span_count_ = 0;
  for (int row = 0; row < rows_; ++row) {
    for (int col = dirty_from_[row]; col < dirty_to_[row]; ++col) {
      if (col == dirty_from_[row] || Cell(row, col) != kWideTail) {
        DrawCell(row, col);
      }
    }
    dirty_from_[row] = columns_;
    dirty_to_[row] = 0;
  }
  DrawOverlay();
  NotifyUpdate();
}

void Console::NewLine() {
  HideCursor();
  cursor_column_ = 0;
  if (cursor_row_ < rows_ - 1) {
    ++cursor_row_;
    return;
  }
  PushHistory();
  ScrollUp();
}

// 画面全体の描き直しは大きい画面で遅いので、内容が変わるセルだけを汚す
void Console::ScrollUp() {
  for (int row = 0; row < rows_; ++row) {
    const bool last = row == rows_ - 1;
    char32_t* text = Line(row);
    bool* reverse = ReverseLine(row);
    int from = columns_;
    int to = 0;
    for (int col = 0; col < columns_; ++col) {
      const char32_t c = last ? 0 : Line(row + 1)[col];
      const bool r = !last && ReverseLine(row + 1)[col];
      if (c != text[col] || r != reverse[col]) {
        text[col] = c;
        reverse[col] = r;
        from = col < from ? col : from;
        to = col + 1;
      }
    }
    MarkDirty(row, from, to);
  }
}

void Console::PushHistory() {
  const int slot = (history_start_ + history_count_) % kHistoryLines;
  memcpy(history_ + slot * columns_, Line(0), columns_ * sizeof(char32_t));
  memcpy(history_reverse_ + slot * columns_, ReverseLine(0),
         columns_ * sizeof(bool));
  if (history_count_ < kHistoryLines) {
    ++history_count_;
  } else {
    history_start_ = (history_start_ + 1) % kHistoryLines;
  }
}

void Console::SnapToBottom() {
  if (view_offset_ != 0) {
    view_offset_ = 0;
    cursor_visible_ = false;
    MarkAllDirty();
  }
}

void Console::ScrollView(int lines) {
  InterruptGuard guard;
  int offset = view_offset_ + lines;
  offset = offset < 0 ? 0 : offset > history_count_ ? history_count_ : offset;
  if (offset == view_offset_) {
    return;
  }
  HideCursor();
  view_offset_ = offset;
  cursor_visible_ = false;
  MarkAllDirty();
  Flush();
}

void Console::ScrollToBottom() {
  InterruptGuard guard;
  if (view_offset_ != 0) {
    SnapToBottom();
    Flush();
  }
}

void Console::NotifyUpdate() {
  if (update_hook_ != nullptr) {
    update_hook_();
  }
}
