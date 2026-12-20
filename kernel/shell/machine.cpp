#include "shell/machine.hpp"

#include "cpu/interrupt_guard.hpp"
#include "drivers/serial.hpp"
#include "interrupt/timer.hpp"
#include "shell/printk.hpp"

namespace {

constexpr char kFrameStart = '\x1e';
constexpr size_t kLineMax = 4096;
constexpr size_t kLogMax = 120;
constexpr size_t kRecordMax = 800;
constexpr size_t kPendingMax = 4096;

bool g_active = false;
bool g_response_open = false;

char g_log[kLogMax];
size_t g_log_len = 0;

char g_pending[kPendingMax];
size_t g_pending_len = 0;
unsigned g_dropped = 0;

char g_line[kLineMax];
size_t g_line_len = 0;
bool g_line_too_long = false;
volatile bool g_line_ready = false;

void Emit(const char* record) {
  if (!g_response_open) {
    SerialWriteRaw(record);
    return;
  }
  size_t n = 0;
  while (record[n] != '\0') {
    ++n;
  }
  if (g_pending_len + n > kPendingMax) {
    ++g_dropped;
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    g_pending[g_pending_len++] = record[i];
  }
}

size_t AppendEscaped(char* buf, size_t len, const char* s, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '"' || c == '\\') {
      buf[len++] = '\\';
      buf[len++] = static_cast<char>(c);
    } else if (c < 0x20 || c >= 0x7f) {
      len += snprintk(buf + len, 7, "\\u%04x", static_cast<unsigned>(c));
    } else {
      buf[len++] = static_cast<char>(c);
    }
  }
  return len;
}

void EmitLog() {
  static char record[kRecordMax];
  size_t len = snprintk(record, sizeof(record),
                        "%c{\"event\":\"log\",\"ms\":%lu,\"text\":\"",
                        kFrameStart,
                        static_cast<unsigned long long>(
                            TimerGetTicks() * 1000 / TimerFrequency()));
  len = AppendEscaped(record, len, g_log, g_log_len);
  record[len++] = '"';
  record[len++] = '}';
  record[len++] = '\n';
  record[len] = '\0';
  g_log_len = 0;
  Emit(record);
}

}  // namespace

bool MachineActive() {
  return g_active;
}

void MachineEnter() {
  InterruptGuard guard;
  g_active = true;
  g_line_len = 0;
  g_line_too_long = false;
  g_line_ready = false;
  g_log_len = 0;
  SerialSetConsoleMirror(false);
  char record[64];
  snprintk(record, sizeof(record), "%c{\"event\":\"mode\",\"mode\":\"machine\"}\n",
           kFrameStart);
  Emit(record);
}

void MachineLeave() {
  InterruptGuard guard;
  g_active = false;
  SerialSetConsoleMirror(true);
}

void MachineAbort() {
  g_active = false;
  SerialSetConsoleMirror(true);
}

void MachineLogChar(char c) {
  if (!g_active || c == '\r') {
    return;
  }
  if (c != '\n') {
    g_log[g_log_len++] = c;
  }
  if ((c == '\n' && g_log_len > 0) || g_log_len == kLogMax) {
    EmitLog();
  }
}

void MachineEndResponse() {
  InterruptGuard guard;
  g_response_open = false;
  if (g_dropped > 0) {
    char record[64];
    snprintk(record, sizeof(record),
             "%c{\"event\":\"log_dropped\",\"count\":%u}\n", kFrameStart,
             g_dropped);
    g_dropped = 0;
    Emit(record);
  }
  g_pending[g_pending_len] = '\0';
  SerialWriteRaw(g_pending);
  g_pending_len = 0;
}

void MachineWrite(const char* s) {
  InterruptGuard guard;
  if (!g_response_open) {
    g_response_open = true;
    SerialPutRaw(kFrameStart);
  }
  SerialWriteRaw(s);
}

void MachineFeed(char c) {
  if (g_line_ready || c == '\r') {
    return;
  }
  if (c == '\n') {
    g_line[g_line_len] = '\0';
    g_line_ready = true;
    return;
  }
  if (g_line_len + 1 < kLineMax) {
    g_line[g_line_len++] = c;
  } else {
    g_line_too_long = true;
  }
}

bool MachineLineReady() {
  return g_line_ready;
}

bool MachineTryGetLine(char* out, size_t max, bool* too_long) {
  InterruptGuard guard;
  if (!g_line_ready) {
    return false;
  }
  size_t i = 0;
  for (; i + 1 < max && g_line[i] != '\0'; ++i) {
    out[i] = g_line[i];
  }
  out[i] = '\0';
  *too_long = g_line_too_long;
  g_line_len = 0;
  g_line_too_long = false;
  g_line_ready = false;
  return true;
}
