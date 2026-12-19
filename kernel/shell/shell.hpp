#pragma once

#include <cstddef>

#include "graphics/console.hpp"

void InitializeShell(Console* console);
// IRQハンドラから呼べる。シェルタスクを入力待ちから起こす
void ShellWake();
// 1行入力されるまで待つ(タスク文脈)。シェルとユーザプロセスのread(0)が共用する
void ShellReadLine(char* line, size_t max);
// 実行中のコマンドの完了後にマシンモードへ入る/出る
void ShellRequestMode(bool machine);
