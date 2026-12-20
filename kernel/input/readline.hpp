#pragma once

#include "graphics/console.hpp"

#include <cstddef>

void InitializeReadLine(Console* console);
void ReadLineSetConsole(Console* console);
Console* ReadLineConsole();
void ReadLinePushChar(char c);
bool ReadLineReady();
bool ReadLineTryGetLine(char* out, size_t max_len);
