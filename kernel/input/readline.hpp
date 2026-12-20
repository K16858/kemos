#pragma once

#include "graphics/console.hpp"

#include <cstddef>

void InitializeReadLine(Console* console);
void ReadLineSetConsole(Console* console);
Console* ReadLineConsole();
// 1文字ずつ受け取る行エディタ。表示文字、\n、\b、Tab、Ctrl-A/E/U、
// ESC [ A/B/C/D/H/F/3~ などのVT100シーケンス(上下は履歴、左右Home/End/Deleteは行編集)を解釈する
void ReadLinePushChar(char c);
bool ReadLineReady();
// 入力が上限を超えた行は *too_long が true になり、中身は捨てられる
bool ReadLineTryGetLine(char* out, size_t max_len, bool* too_long);

// 履歴(新しいものが後ろ)。シェルが実行した行を足す
void ReadLineHistoryAdd(const char* line);
size_t ReadLineHistoryCount();
const char* ReadLineHistoryAt(size_t index);

// Tabが押されたか。補完はVFSを使うため、割り込み禁止のPushCharではなくシェルタスクが行う
bool ReadLineTabPending();
// 押されたTabを取り出し、カーソルより前の入力を prefix へ返す
bool ReadLineTakeTab(char* prefix, size_t max, size_t* length);
// カーソル位置へ文字列を挿入して表示する
void ReadLineInsert(const char* text);
// 編集中の行を、カーソル位置まで含めて再表示する(プロンプトの後に呼ぶ)
void ReadLineReprint();

// rawモード: 行編集とエコーをやめ、キー入力をバイト列(矢印などはESC [ A 形式)で返す。
// 解除するとコンソールの端末状態(反転・カーソル表示)も初期化する
void ReadLineSetRaw(bool raw);
bool ReadLineRaw();
size_t ReadLineRawSpace();
// 変換せずに入れる。満杯ならfalse
bool ReadLinePushRaw(char c);
size_t ReadLineRawPop(char* out, size_t max);
