#pragma once

#include <cstdarg>
#include <cstddef>

#include "graphics/console.hpp"

void SetLogConsole(Console* console);
Console* GetLogConsole();
int printk(const char* format, ...);
int vprintk(const char* format, va_list args);
// コンソールにだけ出力する。マシンモードでもログイベントにならない
int printk_console(const char* format, ...);
int vprintk_console(const char* format, va_list args);
// 書式化なしでコンソールへ出す。log が真ならマシンモードのログイベントにもなる
void PrintkWrite(const char* data, size_t n, bool log);
int snprintk(char* buf, size_t size, const char* format, ...);
int vsnprintk(char* buf, size_t size, const char* format, va_list args);
