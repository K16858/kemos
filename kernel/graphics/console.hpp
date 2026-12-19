#pragma once

#include "graphics/graphics.hpp"

class Console {
    public:
        static const int kRows = 25;
        static const int kColumns = 80;

        Console(PixelWriter& writer, const PixelColor& fg_color, const PixelColor& bg_color);
        void PutString(const char* s);
        void Clear();
        void Repaint();
        void BlinkCursor();
        void HideCursor();

    private:
        void NewLine();
        void Backspace();
        void DrawCursorGlyph(bool show);

        PixelWriter& writer_;
        const PixelColor fg_color_, bg_color_;
        int cursor_row_, cursor_column_;
        bool cursor_visible_;
        char buffer_[kRows][kColumns + 1];
};