#pragma once

#include <stddef.h>

void SerialInit();

// コンソール出力のミラー用。ミラーが無効の間は何も出さない
void SerialMirror(const char* data, size_t n);
void SerialSetConsoleMirror(bool enabled);
// ミラーの設定に関係なく送る。送信FIFOが空になるのを待って16バイトずつ書く
void SerialWrite(const char* data, size_t n);
void SerialPutRaw(char c);
void SerialWriteRaw(const char* s);
// COM1 IRQ4 を IOAPIC 経由で有効にし、受信バイトをリングバッファに溜める
void SerialEnableRx();
bool SerialRxEmpty();
bool SerialRxPop(char* c);
