#pragma once

#include "graphics/console.hpp"
#include "gui/compositor.hpp"

// コンソールをウィンドウのバッファへ描画する端末ウィンドウ。キー入力はreadlineへ渡す
bool TerminalCreate(Compositor& compositor, int x, int y, void (*on_update)());
void TerminalDestroy(Compositor& compositor);
Console* TerminalConsole();
Window* TerminalWindow();
