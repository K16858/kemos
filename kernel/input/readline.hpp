#pragma once

#include "graphics/console.hpp"

#include <cstddef>

void InitializeReadLine(Console* console);
void ReadLineSetConsole(Console* console);
Console* ReadLineConsole();
void ReadLinePushChar(char c);
bool ReadLineReady();
// 入力が上限を超えた行は *too_long が true になり、中身は捨てられる
bool ReadLineTryGetLine(char* out, size_t max_len, bool* too_long);

// rawモード: 行編集とエコーをやめ、キー入力をバイト列(矢印などはESC [ A 形式)で返す。
// 解除するとコンソールの端末状態(反転・カーソル表示)も初期化する
void ReadLineSetRaw(bool raw);
bool ReadLineRaw();
size_t ReadLineRawSpace();
// 変換せずに入れる。満杯ならfalse
bool ReadLinePushRaw(char c);
size_t ReadLineRawPop(char* out, size_t max);
