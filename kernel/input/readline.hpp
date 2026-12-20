#pragma once

#include "graphics/console.hpp"

#include <cstddef>

void InitializeReadLine(Console* console);
void ReadLineSetConsole(Console* console);
Console* ReadLineConsole();
void ReadLinePushChar(char c);
bool ReadLineReady();
bool ReadLineTryGetLine(char* out, size_t max_len);

// rawモード: 行編集とエコーをやめ、キー入力をバイト列(矢印などはESC [ A 形式)で返す。
// 解除するとコンソールの端末状態(反転・カーソル表示)も初期化する
void ReadLineSetRaw(bool raw);
bool ReadLineRaw();
size_t ReadLineRawSpace();
// 変換せずに入れる。満杯ならfalse
bool ReadLinePushRaw(char c);
size_t ReadLineRawPop(char* out, size_t max);
