#pragma once

#include <cstddef>

// マシンモード: シリアル上は 0x1e で始まる1行1レコードのJSONだけを流す。
// 仕様は docs/machine-protocol.md。
bool MachineActive();
void MachineEnter();
void MachineLeave();
// パニック時。通常のテキスト出力をシリアルに戻す
void MachineAbort();

// printkの出力をログイベントにする。行単位で送出する
void MachineLogChar(char c);

// 応答の書き出しはMachineWriteで始まる(先頭に0x1eを付ける)。応答の途中で
// 発生したイベントはMachineEndResponseまで保留し、応答の後ろに出す
void MachineWrite(const char* s);
void MachineEndResponse();

void MachineFeed(char c);
bool MachineLineReady();
// 行が長すぎて捨てられた場合 *too_long が true になる
bool MachineTryGetLine(char* out, size_t max, bool* too_long);
