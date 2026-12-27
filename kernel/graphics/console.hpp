#pragma once

#include <cstddef>

#include "graphics/graphics.hpp"
#include "lib/utf8.hpp"

class Console {
    public:
        static const int kHistoryLines = 1000;

        Console(PixelWriter& writer, const PixelColor& fg_color,
                const PixelColor& bg_color, int columns, int rows);
        ~Console();
        // false ならバッファを確保できておらず、使えない
        bool Allocated() const { return cells_ != nullptr; }
        int Columns() const { return columns_; }
        int Rows() const { return rows_; }
        void PutString(const char* s);
        void PutString(const char* s, size_t n);
        void Clear();
        void Repaint();
        void BlinkCursor();
        void HideCursor();
        void ResetTerminal();
        // 正で過去へ、負で現在へ。出力・クリアで末尾へ戻る
        void ScrollView(int lines);
        void ScrollToBottom();
        // 全角文字は先頭のセルに文字、後続のセルに kWideTail が入る。空は 0。
        // スクロールバック表示中は履歴を含む
        static const char32_t kWideTail = 0xffffffff;
        char32_t Cell(int row, int col) const {
            const char32_t* text;
            const bool* reverse;
            RowSource(row, &text, &reverse);
            return text[col];
        }
        int ViewOffset() const { return view_offset_; }
        int CursorRow() const { return cursor_row_; }
        int CursorColumn() const { return cursor_column_; }
        bool CursorEnabled() const { return cursor_enabled_; }
        void SetUpdateHook(void (*hook)()) { update_hook_ = hook; }
        // UTF-8 text drawn over the screen without changing its cells: preedit
        // at the cursor, popup near it, status at the top right. "" hides one.
        void SetOverlay(const char* preedit, const char* popup,
                        const char* status);
        const char* Preedit() const { return preedit_; }
        const char* Popup() const { return popup_; }
        const char* Status() const { return status_; }

    private:
        void NewLine();
        void SnapToBottom();
        void PushHistory();
        void RowSource(int row, const char32_t** text, const bool** reverse) const;
        void ScrollUp();
        void PutCodePoint(char32_t cp);
        char32_t* Line(int row) const { return cells_ + row * columns_; }
        bool* ReverseLine(int row) const { return reverse_cells_ + row * columns_; }
        void Backspace();
        void DrawCursorGlyph(bool show);
        void DrawCell(int row, int col);
        void ClearCells(int row, int from, int to);
        void PutEscapeChar(char c);
        void ExecuteCsi(char final);
        void MarkDirty(int row, int from, int to);
        void MarkAllDirty();
        void Flush();
        void NotifyUpdate();
        static int OverlayCells(const char* s);
        int DrawOverlayText(const char* s, int row, int col);
        void AddOverlaySpan(int row, int from, int to);
        void DrawOverlay();

        PixelWriter& writer_;
        const PixelColor fg_color_, bg_color_;
        const int columns_, rows_;
        int cursor_row_, cursor_column_;
        bool cursor_visible_;
        bool cursor_enabled_;
        bool reverse_;
        enum class EscState : uint8_t { kPlain, kEsc, kCsi };
        EscState esc_state_;
        int param_count_;
        int params_[2];
        bool csi_private_;
        void (*update_hook_)();
        Utf8Decoder decoder_;
        // cells_ が確保した1ブロックの先頭で、以下はその中を指す
        char32_t* cells_;
        char32_t* history_;
        int* dirty_from_;
        int* dirty_to_;
        bool* reverse_cells_;
        bool* history_reverse_;
        int history_start_;
        int history_count_;
        int view_offset_;
        static const int kOverlaySpans = 16;
        struct Span { int row, from, to; };
        char preedit_[256];
        char popup_[512];
        char status_[8];
        Span spans_[kOverlaySpans];
        int span_count_;
};