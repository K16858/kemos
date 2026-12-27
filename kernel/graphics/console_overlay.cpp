#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "graphics/console.hpp"
#include "graphics/font.hpp"
#include "shell/printk.hpp"

void Console::SetOverlay(const char* preedit, const char* popup,
                         const char* status) {
  InterruptGuard guard;
  SnapToBottom();
  HideCursor();
  snprintk(preedit_, sizeof(preedit_), "%s", preedit);
  snprintk(popup_, sizeof(popup_), "%s", popup);
  snprintk(status_, sizeof(status_), "%s", status);
  Flush();
}

int Console::OverlayCells(const char* s) {
  const size_t len = strlen(s);
  int cells = 0;
  for (size_t i = 0; i < len;) {
    char32_t cp;
    i += Utf8Decode(s + i, len - i, &cp);
    cells += LookupGlyph(cp).cells;
  }
  return cells;
}

// Draws in reverse video from (row, col), wrapping; returns the last row used.
int Console::DrawOverlayText(const char* s, int row, int col) {
  const size_t len = strlen(s);
  int from = col;
  for (size_t i = 0; i < len;) {
    char32_t cp;
    i += Utf8Decode(s + i, len - i, &cp);
    const Glyph glyph = LookupGlyph(cp);
    if (col + glyph.cells > columns_) {
      AddOverlaySpan(row, from, col);
      if (++row == rows_) {
        return rows_ - 1;
      }
      col = from = 0;
    }
    writer_.DrawGlyph(8 * col, 16 * row, glyph.bitmap, glyph.cells, bg_color_,
                      fg_color_);
    col += glyph.cells;
  }
  AddOverlaySpan(row, from, col);
  return row;
}

void Console::AddOverlaySpan(int row, int from, int to) {
  if (from < to && span_count_ < kOverlaySpans) {
    spans_[span_count_++] = {row, from, to};
  }
}

void Console::DrawOverlay() {
  if (view_offset_ != 0) {
    return;
  }
  if (status_[0] != '\0') {
    DrawOverlayText(status_, 0, columns_ - OverlayCells(status_));
  }
  int top = cursor_row_;
  int bottom = cursor_row_;
  if (preedit_[0] != '\0') {
    const int overflow =
        cursor_row_ + (cursor_column_ + OverlayCells(preedit_)) / columns_ -
        (rows_ - 1);
    top = overflow > 0 ? cursor_row_ - overflow : cursor_row_;
    bottom = DrawOverlayText(preedit_, top, cursor_column_);
  }
  if (popup_[0] != '\0') {
    const int rows = (OverlayCells(popup_) + columns_ - 1) / columns_;
    DrawOverlayText(popup_, bottom + rows < rows_ ? bottom + 1 : top - rows,
                    0);
  }
}
