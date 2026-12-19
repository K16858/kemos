#include "shell/printk.hpp"

#include <cstdarg>
#include <cstdint>

#include "cpu/interrupt_guard.hpp"

namespace {

Console* g_log_console = nullptr;

void PutChar(char c) {
  if (g_log_console == nullptr) {
    return;
  }
  char buf[2] = {c, '\0'};
  g_log_console->PutString(buf);
}

void PutString(const char* s) {
  if (g_log_console == nullptr || s == nullptr) {
    return;
  }
  g_log_console->PutString(s);
}

void PutUint(uint64_t value, unsigned base, bool uppercase, int width = 0,
             char pad = ' ') {
  char buf[32];
  int i = 0;
  if (value == 0) {
    buf[i++] = '0';
  }
  while (value > 0) {
    const uint64_t digit = value % base;
    if (digit < 10) {
      buf[i++] = static_cast<char>('0' + digit);
    } else {
      buf[i++] = static_cast<char>((uppercase ? 'A' : 'a') + (digit - 10));
    }
    value /= base;
  }
  for (int n = i; n < width; ++n) {
    PutChar(pad);
  }
  while (i > 0) {
    PutChar(buf[--i]);
  }
}

void PutInt(int64_t value, int width, char pad) {
  if (value < 0) {
    PutChar('-');
    PutUint(static_cast<uint64_t>(-value), 10, false, width - 1, pad);
  } else {
    PutUint(static_cast<uint64_t>(value), 10, false, width, pad);
  }
}

}  // namespace

void SetLogConsole(Console* console) {
  g_log_console = console;
}

int vprintk(const char* format, va_list args) {
  if (format == nullptr) {
    return 0;
  }
  InterruptGuard guard;

  int written = 0;

  for (const char* p = format; *p != '\0'; ++p) {
    if (*p != '%') {
      PutChar(*p);
      ++written;
      continue;
    }

    ++p;
    if (*p == '\0') {
      break;
    }

    const char pad = *p == '0' ? '0' : ' ';
    int width = 0;
    while (*p >= '0' && *p <= '9') {
      width = width * 10 + (*p - '0');
      ++p;
    }

    bool is_long = false;
    if (*p == 'l') {
      is_long = true;
      ++p;
      if (*p == '\0') {
        break;
      }
    }

    switch (*p) {
      case '%':
        PutChar('%');
        ++written;
        break;
      case 'c': {
        const char c = static_cast<char>(va_arg(args, int));
        PutChar(c);
        ++written;
        break;
      }
      case 's': {
        const char* s = va_arg(args, const char*);
        if (s == nullptr) {
          s = "(null)";
        }
        for (const char* q = s; *q != '\0'; ++q) {
          PutChar(*q);
          ++written;
        }
        break;
      }
      case 'd':
        PutInt(va_arg(args, int), width, pad);
        ++written;
        break;
      case 'u':
        PutUint(is_long ? va_arg(args, unsigned long long)
                        : va_arg(args, unsigned int),
                10, false, width, pad);
        ++written;
        break;
      case 'x':
        PutUint(is_long ? va_arg(args, unsigned long long)
                        : va_arg(args, unsigned int),
                16, false, width, pad);
        ++written;
        break;
      case 'p': {
        PutString("0x");
        PutUint(reinterpret_cast<uint64_t>(va_arg(args, void*)), 16, false);
        written += 2;
        break;
      }
      default:
        PutChar('%');
        PutChar(*p);
        written += 2;
        break;
    }
  }

  return written;
}

int printk(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = vprintk(format, args);
  va_end(args);
  return written;
}
