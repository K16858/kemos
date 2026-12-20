#include "input/readline.hpp"

#include "cpu/interrupt_guard.hpp"

namespace {

constexpr size_t kReadLineMax = 4096;

Console* g_console = nullptr;
char g_buffer[kReadLineMax];
size_t g_length = 0;
volatile bool g_line_ready = false;
enum class EscapeState { kNone, kEscape, kCsi };
EscapeState g_escape = EscapeState::kNone;

void Echo(char c) {
  if (g_console == nullptr) {
    return;
  }
  char buf[2] = {c, '\0'};
  g_console->PutString(buf);
}

}  // namespace

void InitializeReadLine(Console* console) {
  g_console = console;
  g_length = 0;
  g_line_ready = false;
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
    return;
  }
  g_buffer[g_length++] = c;
  g_buffer[g_length] = '\0';
  Echo(c);
}

bool ReadLineReady() {
  return g_line_ready;
}

bool ReadLineTryGetLine(char* out, size_t max_len) {
  InterruptGuard guard;
  if (!g_line_ready || out == nullptr || max_len == 0) {
    return false;
  }

  size_t i = 0;
  for (; i + 1 < max_len && g_buffer[i] != '\0'; ++i) {
    out[i] = g_buffer[i];
  }
  out[i] = '\0';

  g_length = 0;
  g_buffer[0] = '\0';
  g_line_ready = false;
  return true;
}
