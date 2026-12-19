#pragma once

#include "graphics/console.hpp"

void InitializeShell(Console* console);
// IRQハンドラから呼べる。シェルタスクを入力待ちから起こす
void ShellWake();
