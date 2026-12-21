#include "shell/printk.hpp"

#include <cstdarg>
#include <cstddef>
#include <cstdint>

#include "cpu/interrupt_guard.hpp"
#include "shell/machine.hpp"

namespace {

Console* g_log_console = nullptr;

struct Sink {
  void (*put)(Sink& sink, char c);
  char* buf;
  size_t size;
  size_t len;
  bool to_log;
  char pending[512];
  size_t pending_len;
};

void FlushConsole(Sink& sink) {
  if (sink.pending_len > 0) {
    sink.pending[sink.pending_len] = '\0';
    g_log_console->PutString(sink.pending);
    sink.pending_len = 0;
  }
}

void ConsolePut(Sink& sink, char c) {
  if (g_log_console == nullptr) {
    return;
  }
  if (c != '\0') {
    sink.pending[sink.pending_len++] = c;
    if (sink.pending_len == sizeof(sink.pending) - 1) {
      FlushConsole(sink);
    }
  }
  if (sink.to_log) {
    MachineLogChar(c);
  }
}

void BufferPut(Sink& sink, char c) {
  if (sink.len + 1 < sink.size) {
    sink.buf[sink.len] = c;
  }
  ++sink.len;
}

void PutChar(Sink& sink, char c) {
  sink.put(sink, c);
}

void PutString(Sink& sink, const char* s) {
  for (; *s != '\0'; ++s) {
    PutChar(sink, *s);
  }
}

void PutUint(Sink& sink, uint64_t value, unsigned base, bool uppercase,
             int width = 0, char pad = ' ') {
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
    PutChar(sink, pad);
  }
  while (i > 0) {
    PutChar(sink, buf[--i]);
  }
}

void PutInt(Sink& sink, int64_t value, int width, char pad) {
  if (value < 0) {
    PutChar(sink, '-');
    PutUint(sink, static_cast<uint64_t>(-value), 10, false, width - 1, pad);
  } else {
    PutUint(sink, static_cast<uint64_t>(value), 10, false, width, pad);
  }
}

int Format(Sink& sink, const char* format, va_list args) {
  if (format == nullptr) {
    return 0;
  }
  int written = 0;
  for (const char* p = format; *p != '\0'; ++p) {
    if (*p != '%') {
      PutChar(sink, *p);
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
        PutChar(sink, '%');
        ++written;
        break;
      case 'c': {
        const char c = static_cast<char>(va_arg(args, int));
        PutChar(sink, c);
        ++written;
        break;
      }
      case 's': {
        const char* s = va_arg(args, const char*);
        if (s == nullptr) {
          s = "(null)";
        }
        for (const char* q = s; *q != '\0'; ++q) {
          PutChar(sink, *q);
          ++written;
        }
        break;
      }
      case 'd':
        PutInt(sink, va_arg(args, int), width, pad);
        ++written;
        break;
      case 'u':
        PutUint(sink, is_long ? va_arg(args, unsigned long long)
                        : va_arg(args, unsigned int),
                10, false, width, pad);
        ++written;
        break;
      case 'x':
        PutUint(sink, is_long ? va_arg(args, unsigned long long)
                        : va_arg(args, unsigned int),
                16, false, width, pad);
        ++written;
        break;
      case 'p': {
        PutString(sink, "0x");
        PutUint(sink, reinterpret_cast<uint64_t>(va_arg(args, void*)), 16, false);
        written += 2;
        break;
      }
      default:
        PutChar(sink, '%');
        PutChar(sink, *p);
        written += 2;
        break;
    }
  }

  return written;
}

}  // namespace

void SetLogConsole(Console* console) {
  g_log_console = console;
}

Console* GetLogConsole() {
  return g_log_console;
}

int vprintk(const char* format, va_list args) {
  InterruptGuard guard;
  Sink sink{ConsolePut, nullptr, 0, 0, true, {}, 0};
  const int written = Format(sink, format, args);
  FlushConsole(sink);
  return written;
}

int vprintk_console(const char* format, va_list args) {
  InterruptGuard guard;
  Sink sink{ConsolePut, nullptr, 0, 0, false, {}, 0};
  const int written = Format(sink, format, args);
  FlushConsole(sink);
  return written;
}

void PrintkWrite(const char* data, size_t n, bool log) {
  InterruptGuard guard;
  if (g_log_console == nullptr) {
    return;
  }
  g_log_console->PutString(data, n);
  if (log) {
    for (size_t i = 0; i < n; ++i) {
      MachineLogChar(data[i]);
    }
  }
}

int vsnprintk(char* buf, size_t size, const char* format, va_list args) {
  Sink sink{BufferPut, buf, size, 0, false, {}, 0};
  Format(sink, format, args);
  if (size > 0) {
    buf[sink.len < size ? sink.len : size - 1] = '\0';
  }
  return static_cast<int>(sink.len);
}

int printk(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = vprintk(format, args);
  va_end(args);
  return written;
}

int printk_console(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = vprintk_console(format, args);
  va_end(args);
  return written;
}

int snprintk(char* buf, size_t size, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = vsnprintk(buf, size, format, args);
  va_end(args);
  return written;
}
