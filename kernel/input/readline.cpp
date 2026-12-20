#include "input/readline.hpp"

#include "cpu/interrupt_guard.hpp"

namespace {

constexpr size_t kReadLineMax = 4096;
constexpr size_t kRawMax = 256;

Console* g_console = nullptr;
char g_buffer[kReadLineMax];
size_t g_length = 0;
volatile bool g_line_ready = false;
enum class EscapeState { kNone, kEscape, kCsi };
EscapeState g_escape = EscapeState::kNone;
bool g_raw = false;
char g_raw_buffer[kRawMax];
size_t g_raw_head = 0;
size_t g_raw_tail = 0;
bool g_too_long = false;

void Echo(char c) {
  if (g_console == nullptr) {
    return;
  }
  char buf[2] = {c, '\0'};
  g_console->PutString(buf);
}

size_t RawSpace() {
  return (g_raw_tail + kRawMax - g_raw_head - 1) % kRawMax;
}

bool PushRaw(char c) {
  const size_t next = (g_raw_head + 1) % kRawMax;
  if (next == g_raw_tail) {
    return false;
  }
  g_raw_buffer[g_raw_head] = c;
  g_raw_head = next;
  return true;
}

}  // namespace

void InitializeReadLine(Console* console) {
  g_console = console;
  g_length = 0;
  g_line_ready = false;
  g_too_long = false;
  for (size_t i = 0; i < kReadLineMax; ++i) {
    g_buffer[i] = 0;
  }
}

void ReadLineSetConsole(Console* console) {
  g_console = console;
}

Console* ReadLineConsole() {
  return g_console;
}

void ReadLinePushChar(char c) {
  InterruptGuard guard;
  if (g_raw) {
    PushRaw(c);
    return;
  }
  if (g_line_ready) {
    return;
  }

  // Escape sequences (navigation keys) and other control keys are not
  // handled by the line editor yet.
  if (g_escape == EscapeState::kEscape) {
    g_escape = c == '[' ? EscapeState::kCsi : EscapeState::kNone;
    return;
  }
  if (g_escape == EscapeState::kCsi) {
    if (c >= 0x40 && c <= 0x7e) {
      g_escape = EscapeState::kNone;
    }
    return;
  }
  if (c == '\x1b') {
    g_escape = EscapeState::kEscape;
    return;
  }
  if (c != '\n' && c != '\b' && static_cast<unsigned char>(c) < 0x20) {
    return;
  }

  if (c == '\n') {
    g_buffer[g_length] = '\0';
    Echo('\n');
    g_line_ready = true;
    return;
  }

  if (c == '\b') {
    if (g_length > 0) {
      --g_length;
      g_buffer[g_length] = '\0';
      Echo('\b');
    }
    return;
  }

  if (g_length + 1 >= kReadLineMax) {
    g_too_long = true;
    return;
  }
  g_buffer[g_length++] = c;
  g_buffer[g_length] = '\0';
  Echo(c);
}

bool ReadLineReady() {
  return g_line_ready;
}

bool ReadLineTryGetLine(char* out, size_t max_len, bool* too_long) {
  InterruptGuard guard;
  if (!g_line_ready || out == nullptr || max_len == 0) {
    return false;
  }

  size_t i = 0;
  for (; i + 1 < max_len && g_buffer[i] != '\0'; ++i) {
    out[i] = g_buffer[i];
  }
  out[i] = '\0';
  *too_long = g_too_long;

  g_too_long = false;
  g_length = 0;
  g_buffer[0] = '\0';
  g_line_ready = false;
  return true;
}

void ReadLineSetRaw(bool raw) {
  InterruptGuard guard;
  g_raw = raw;
  g_raw_head = 0;
  g_raw_tail = 0;
  g_length = 0;
  g_buffer[0] = '\0';
  g_line_ready = false;
  if (!raw && g_console != nullptr) {
    g_console->ResetTerminal();
  }
}

bool ReadLineRaw() {
  return g_raw;
}

size_t ReadLineRawSpace() {
  InterruptGuard guard;
  return RawSpace();
}

bool ReadLinePushRaw(char c) {
  InterruptGuard guard;
  return PushRaw(c);
}

size_t ReadLineRawPop(char* out, size_t max) {
  InterruptGuard guard;
  size_t n = 0;
  while (n < max && g_raw_tail != g_raw_head) {
    out[n++] = g_raw_buffer[g_raw_tail];
    g_raw_tail = (g_raw_tail + 1) % kRawMax;
  }
  return n;
}
