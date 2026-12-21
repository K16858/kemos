#pragma once

#include <cstddef>

#include "graphics/graphics.hpp"

class Console {
    public:
        static const int kRows = 25;
        static const int kColumns = 80;

        Console(PixelWriter& writer, const PixelColor& fg_color, const PixelColor& bg_color);
        void PutString(const char* s);
        void PutString(const char* s, size_t n);
        void Clear();
        void Repaint();
        void BlinkCursor();
        void HideCursor();
        void ResetTerminal();
        const char* Row(int row) const { return buffer_[row]; }
        int CursorRow() const { return cursor_row_; }
        int CursorColumn() const { return cursor_column_; }
        bool CursorEnabled() const { return cursor_enabled_; }
        void SetUpdateHook(void (*hook)()) { update_hook_ = hook; }

    private:
        void NewLine();
        void Backspace();
        void DrawCursorGlyph(bool show);
        void DrawCell(int row, int col);
        void ClearCells(int row, int from, int to);
        void PutEscapeChar(char c);
        void ExecuteCsi(char final);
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
        void (*update_hook_)();
        char buffer_[kRows][kColumns + 1];
        bool reverse_cells_[kRows][kColumns];
};