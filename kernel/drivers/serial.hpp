#pragma once

void SerialInit();
void SerialPutChar(char c);
bool SerialDataReady();
void SerialPoll();
