#pragma once

#include <cstddef>

#include "graphics/graphics.hpp"
#include "lib/utf8.hpp"

class Console {
    public:
        static const int kRows = 25;
        static const int kColumns = 80;
        static const int kHistoryLines = 1000;

        Console(PixelWriter& writer, const PixelColor& fg_color, const PixelColor& bg_color);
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

    private:
        void NewLine();
        void SnapToBottom();
        void PushHistory();
        void RowSource(int row, const char32_t** text, const bool** reverse) const;
        void PutCodePoint(char32_t cp);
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

        PixelWriter& writer_;
        const PixelColor fg_color_, bg_color_;
        int cursor_row_, cursor_column_;
        bool cursor_visible_;
        bool cursor_enabled_;
        bool reverse_;
        enum class EscState : uint8_t { kPlain, kEsc, kCsi };
        EscState esc_state_;
        int param_count_;
        int params_[2];
        bool csi_private_;
        uint32_t dirty_;
        int dirty_from_[kRows];
        int dirty_to_[kRows];
        void (*update_hook_)();
        Utf8Decoder decoder_;
        char32_t buffer_[kRows][kColumns];
        bool reverse_cells_[kRows][kColumns];
        char32_t history_[kHistoryLines][kColumns];
        bool history_reverse_[kHistoryLines][kColumns];
        int history_start_;
        int history_count_;
        int view_offset_;
};