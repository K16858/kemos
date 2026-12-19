#pragma once

#include <cstdarg>

#include "graphics/console.hpp"

void SetLogConsole(Console* console);
int printk(const char* format, ...);
int vprintk(const char* format, va_list args);
