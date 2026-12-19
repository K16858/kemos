#pragma once

void SerialInit();
void SerialPutChar(char c);
// COM1 IRQ4 を IOAPIC 経由で有効にし、受信バイトをリングバッファに溜める
void SerialEnableRx();
bool SerialRxEmpty();
bool SerialRxPop(char* c);
