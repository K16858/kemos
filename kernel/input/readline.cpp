#include "input/readline.hpp"

#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "graphics/font.hpp"
#include "lib/utf8.hpp"

namespace {

constexpr size_t kReadLineMax = 4096;
constexpr size_t kHistoryMax = 64;
constexpr size_t kHistoryLine = 512;
constexpr size_t kChunk = 96;
constexpr size_t kRawMax = 256;
constexpr unsigned kShiftModifier = 2;
constexpr int kScrollPage = Console::kRows - 1;

enum class Escape { kNone, kEsc, kCsi };

Console* g_console = nullptr;
char g_buffer[kReadLineMax];
size_t g_length = 0;
size_t g_cursor = 0;
volatile bool g_line_ready = false;
bool g_too_long = false;
volatile bool g_tab_pending = false;

Escape g_escape = Escape::kNone;
unsigned g_param = 0;
unsigned g_prev_param = 0;
bool g_has_modifier = false;

char g_history[kHistoryMax][kHistoryLine];
size_t g_history_start = 0;
size_t g_history_count = 0;
// 履歴を辿っている位置。g_history_count なら編集中の行
size_t g_history_pos = 0;
char g_saved[kReadLineMax];

uint8_t g_utf8[4];
size_t g_utf8_length = 0;
size_t g_utf8_total = 0;

bool g_raw = false;
char g_raw_buffer[kRawMax];
size_t g_raw_head = 0;
size_t g_raw_tail = 0;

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

void Print(const char* s, size_t n) {
  if (g_console == nullptr) {
    return;
  }
  char chunk[kChunk + 1];
  while (n > 0) {
    const size_t part = n < kChunk ? n : kChunk;
    memcpy(chunk, s, part);
    chunk[part] = '\0';
    g_console->PutString(chunk);
    s += part;
    n -= part;
  }
}

void Repeat(const char* unit, size_t unit_len, size_t times) {
  char chunk[kChunk + 1];
  while (times > 0) {
    size_t n = 0;
    while (times > 0 && n + unit_len <= kChunk) {
      memcpy(chunk + n, unit, unit_len);
      n += unit_len;
      --times;
    }
    Print(chunk, n);
  }
}

size_t PrevStart(size_t position) {
  do {
    --position;
  } while (position > 0 && (static_cast<uint8_t>(g_buffer[position]) & 0xc0) == 0x80);
  return position;
}

size_t CharLength(size_t position) {
  char32_t cp;
  return Utf8Decode(g_buffer + position, g_length - position, &cp);
}

struct Extent {
  size_t cells = 0;
  size_t chars = 0;
};

Extent Measure(size_t from, size_t to) {
  Extent extent;
  while (from < to) {
    char32_t cp;
    from += Utf8Decode(g_buffer + from, g_length - from, &cp);
    extent.cells += LookupGlyph(cp).cells;
    ++extent.chars;
  }
  return extent;
}

void MoveLeft(size_t n) { Repeat("\x1b[D", 3, n); }

void MoveRight(size_t n) { Repeat("\x1b[C", 3, n); }

// 画面上のカーソルをg_cursorからpositionへ動かし、g_cursorも更新する
void MoveTo(size_t position) {
  if (position < g_cursor) {
    MoveLeft(Measure(position, g_cursor).cells);
  } else {
    MoveRight(Measure(g_cursor, position).cells);
  }
  g_cursor = position;
}

void Insert(const char* text, size_t n) {
  if (g_length + n >= kReadLineMax) {
    g_too_long = true;
    return;
  }
  memmove(g_buffer + g_cursor + n, g_buffer + g_cursor, g_length - g_cursor + 1);
  memcpy(g_buffer + g_cursor, text, n);
  g_length += n;
  g_cursor += n;
  Print(g_buffer + g_cursor - n, g_length - g_cursor + n);
  MoveLeft(Measure(g_cursor, g_length).cells);
}

void EraseRange(size_t from, size_t to) {
  MoveTo(to);
  const Extent erased = Measure(from, to);
  Repeat("\b", 1, erased.chars);
  g_cursor = from;
  memmove(g_buffer + from, g_buffer + to, g_length - to + 1);
  g_length -= to - from;
  Print(g_buffer + from, g_length - from);
  Repeat(" ", 1, erased.cells);
  MoveLeft(Measure(from, g_length).cells + erased.cells);
}

void ReplaceLine(const char* text) {
  MoveTo(g_length);
  Repeat("\b", 1, Measure(0, g_length).chars);
  g_length = 0;
  g_cursor = 0;
  g_buffer[0] = '\0';
  Insert(text, strlen(text));
}

const char* HistoryEntry(size_t index) {
  return g_history[(g_history_start + index) % kHistoryMax];
}

void Recall(bool older) {
  if (older ? g_history_pos == 0 : g_history_pos >= g_history_count) {
    return;
  }
  if (g_history_pos == g_history_count) {
    memcpy(g_saved, g_buffer, g_length + 1);
  }
  g_history_pos += older ? -1 : 1;
  ReplaceLine(g_history_pos == g_history_count ? g_saved
                                               : HistoryEntry(g_history_pos));
}

void Navigate(char final, unsigned param, unsigned modifier) {
  if (final == '~' && modifier == kShiftModifier &&
      (param == 5 || param == 6)) {
    if (g_console != nullptr) {
      g_console->ScrollView(param == 5 ? kScrollPage : -kScrollPage);
    }
    return;
  }
  if (g_console != nullptr) {
    g_console->ScrollToBottom();
  }
  switch (final) {
    case 'A':
      Recall(true);
      break;
    case 'B':
      Recall(false);
      break;
    case 'C':
      if (g_cursor < g_length) {
        MoveTo(g_cursor + CharLength(g_cursor));
      }
      break;
    case 'D':
      if (g_cursor > 0) {
        MoveTo(PrevStart(g_cursor));
      }
      break;
    case 'H':
      MoveTo(0);
      break;
    case 'F':
      MoveTo(g_length);
      break;
    case '~':
      if (param == 1 || param == 7) {
        MoveTo(0);
      } else if (param == 4 || param == 8) {
        MoveTo(g_length);
      } else if (param == 3 && g_cursor < g_length) {
        EraseRange(g_cursor, g_cursor + CharLength(g_cursor));
      }
      break;
  }
}

void PushEscape(char c) {
  if (g_escape == Escape::kEsc) {
    g_escape = (c == '[' || c == 'O') ? Escape::kCsi : Escape::kNone;
    g_param = 0;
    g_prev_param = 0;
    g_has_modifier = false;
  } else if (c >= '0' && c <= '9') {
    g_param = g_param * 10 + static_cast<unsigned>(c - '0');
  } else if (c == ';') {
    g_prev_param = g_param;
    g_param = 0;
    g_has_modifier = true;
  } else {
    g_escape = Escape::kNone;
    if (g_has_modifier) {
      Navigate(c, g_prev_param, g_param);
    } else {
      Navigate(c, g_param, 0);
    }
  }
}

// 0x80以上のバイトを1文字分ためて挿入する。ためている間や不正な並びは true を返して捨てる
bool PushUtf8(char c) {
  const uint8_t byte = static_cast<uint8_t>(c);
  if (byte < 0x80) {
    g_utf8_length = 0;
    return false;
  }
  if (byte >= 0xc0) {
    g_utf8_length = 0;
    g_utf8_total = byte >= 0xf0 ? 4 : byte >= 0xe0 ? 3 : 2;
  } else if (g_utf8_length == 0) {
    return true;
  }
  g_utf8[g_utf8_length++] = byte;
  if (g_utf8_length == g_utf8_total) {
    g_utf8_length = 0;
    char32_t cp;
    if (Utf8Decode(reinterpret_cast<const char*>(g_utf8), g_utf8_total, &cp) ==
        g_utf8_total) {
      Insert(reinterpret_cast<const char*>(g_utf8), g_utf8_total);
    }
  }
  return true;
}

}  // namespace

void InitializeReadLine(Console* console) {
  g_console = console;
  g_length = 0;
  g_cursor = 0;
  g_line_ready = false;
  g_too_long = false;
  g_tab_pending = false;
  g_escape = Escape::kNone;
  g_buffer[0] = '\0';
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
  if (g_escape != Escape::kNone) {
    PushEscape(c);
    return;
  }

  if (c != '\x1b' && g_console != nullptr) {
    g_console->ScrollToBottom();
  }
  if (PushUtf8(c)) {
    return;
  }
  switch (c) {
    case '\x1b':
      g_escape = Escape::kEsc;
      break;
    case '\n':
      g_line_ready = true;
      Print("\n", 1);
      break;
    case '\b':
      if (g_cursor > 0) {
        EraseRange(PrevStart(g_cursor), g_cursor);
      }
      break;
    case '\t':
      g_tab_pending = true;
      break;
    case '\x01':
      MoveTo(0);
      break;
    case '\x05':
      MoveTo(g_length);
      break;
    case '\x15':
      EraseRange(0, g_cursor);
      break;
    default:
      if (c >= 0x20 && c < 0x7f) {
        Insert(&c, 1);
      }
      break;
  }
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
  g_tab_pending = false;
  g_length = 0;
  g_cursor = 0;
  g_buffer[0] = '\0';
  g_history_pos = g_history_count;
  g_line_ready = false;
  return true;
}

void ReadLineHistoryAdd(const char* line) {
  InterruptGuard guard;
  const size_t n = strlen(line);
  if (n == 0 || n >= kHistoryLine ||
      (g_history_count > 0 &&
       strcmp(HistoryEntry(g_history_count - 1), line) == 0)) {
    return;
  }
  if (g_history_count == kHistoryMax) {
    g_history_start = (g_history_start + 1) % kHistoryMax;
    --g_history_count;
  }
  memcpy(g_history[(g_history_start + g_history_count) % kHistoryMax], line,
         n + 1);
  ++g_history_count;
  g_history_pos = g_history_count;
}

size_t ReadLineHistoryCount() { return g_history_count; }

const char* ReadLineHistoryAt(size_t index) { return HistoryEntry(index); }

bool ReadLineTabPending() { return g_tab_pending; }

bool ReadLineTakeTab(char* prefix, size_t max, size_t* length) {
  InterruptGuard guard;
  if (!g_tab_pending) {
    return false;
  }
  g_tab_pending = false;
  const size_t n = g_cursor < max - 1 ? g_cursor : max - 1;
  memcpy(prefix, g_buffer, n);
  prefix[n] = '\0';
  *length = n;
  return true;
}

void ReadLineInsert(const char* text) {
  InterruptGuard guard;
  if (!g_line_ready) {
    Insert(text, strlen(text));
  }
}

void ReadLineReprint() {
  InterruptGuard guard;
  Print(g_buffer, g_length);
  MoveLeft(Measure(g_cursor, g_length).cells);
}

void ReadLineSetRaw(bool raw) {
  InterruptGuard guard;
  g_raw = raw;
  g_raw_head = 0;
  g_raw_tail = 0;
  g_length = 0;
  g_cursor = 0;
  g_buffer[0] = '\0';
  g_line_ready = false;
  g_tab_pending = false;
  g_escape = Escape::kNone;
  if (!raw && g_console != nullptr) {
    g_console->ResetTerminal();
  }
}

bool ReadLineRaw() { return g_raw; }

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
