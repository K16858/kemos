#include "input/ime.hpp"

#include <cstring>

#include "graphics/console.hpp"
#include "input/readline.hpp"
#include "input/romaji.hpp"
#include "input/skk_dict.hpp"
#include "lib/utf8.hpp"
#include "shell/printk.hpp"

namespace {

// kReading is SKK's ▽ (typing what to convert), kConvert its ▼.
enum class State { kDirect, kReading, kConvert };

constexpr int kInlineCandidates = 4;
constexpr int kListPage = 7;
constexpr char kCancel = '\x07';

bool g_enabled = false;
bool g_katakana = false;
State g_state = State::kDirect;
Romaji g_romaji;
void (*g_out)(char);

char g_reading[128];
// Consonant that starts the okurigana (0 = none) and the okurigana typed.
char g_okuri_letter = 0;
char g_okuri[32];

const char* g_candidates;
size_t g_candidates_len;
int g_count;
int g_index;

const char* g_notice = nullptr;

void Emit(const char* s, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    g_out(s[i]);
  }
}

void Emit(const char* s) { Emit(s, strlen(s)); }

// Appends n bytes, cut short if they do not fit.
void Append(char* to, size_t cap, const char* s, size_t n) {
  const size_t used = strlen(to);
  if (n > cap - 1 - used) {
    n = cap - 1 - used;
  }
  memcpy(to + used, s, n);
  to[used + n] = '\0';
}

void Append(char* to, size_t cap, const char* s) {
  Append(to, cap, s, strlen(s));
}

// Appends hiragana to `to`, as katakana if asked. Stops before overflowing.
void AppendKana(char* to, size_t cap, const char* hiragana, bool katakana) {
  size_t used = strlen(to);
  const size_t len = strlen(hiragana);
  for (size_t i = 0; i < len;) {
    char32_t cp;
    i += Utf8Decode(hiragana + i, len - i, &cp);
    if (katakana && cp >= 0x3041 && cp <= 0x3096) {
      cp += 0x60;
    }
    if (used + 4 >= cap) {
      break;
    }
    used += Utf8Encode(cp, to + used);
  }
  to[used] = '\0';
}

void EmitKana(const char* hiragana, bool katakana) {
  char text[sizeof(g_reading) + sizeof(g_okuri)] = "";
  AppendKana(text, sizeof(text), hiragana, katakana);
  Emit(text);
}

void DropOkuri() {
  g_okuri_letter = 0;
  g_okuri[0] = '\0';
}

void EndSegment() {
  g_state = State::kDirect;
  g_reading[0] = '\0';
  DropOkuri();
}

const char* Candidate(int index, size_t* len) {
  const char* from = g_candidates;
  const char* end = g_candidates + g_candidates_len;
  for (;;) {
    const char* to = from;
    while (to < end && *to != '/') {
      ++to;
    }
    if (index-- == 0) {
      *len = to - from;
      return from;
    }
    from = to + 1;
  }
}

// Sends the segment to the application: the chosen candidate, or the reading
// when not converting. Unfinished romaji stays.
void Commit() {
  if (g_state == State::kConvert) {
    size_t len;
    const char* word = Candidate(g_index, &len);
    Emit(word, len);
  } else {
    EmitKana(g_reading, g_katakana);
  }
  EmitKana(g_okuri, g_katakana);
  EndSegment();
}

// Leaves the okurigana as part of the reading when it cannot be converted.
void Refuse(const char* notice) {
  g_notice = notice;
  Append(g_reading, sizeof(g_reading), g_okuri);
  DropOkuri();
}

void Convert() {
  if (!SkkLoad()) {
    Refuse("変換できません: /lib/skk.dic がありません");
    return;
  }
  char key[sizeof(g_reading) + 1];
  const char letter[] = {g_okuri_letter, '\0'};
  snprintk(key, sizeof(key), "%s%s", g_reading, letter);
  g_candidates = SkkLookup(key, &g_candidates_len);
  if (g_candidates == nullptr) {
    Refuse("候補がありません");
    return;
  }
  g_count = 1;
  for (size_t i = 0; i < g_candidates_len; ++i) {
    g_count += g_candidates[i] == '/';
  }
  g_index = 0;
  g_state = State::kConvert;
}

// Takes kana completed by the romaji input.
void Kana(const char* kana) {
  if (kana[0] == '\0') {
    return;
  }
  if (g_state == State::kDirect) {
    EmitKana(kana, g_katakana);
  } else if (g_okuri_letter == 0) {
    AppendKana(g_reading, sizeof(g_reading), kana, false);
  } else {
    AppendKana(g_okuri, sizeof(g_okuri), kana, false);
    // SKK converts as soon as the okurigana is complete; っ needs one more.
    const size_t n = strlen(g_okuri);
    if (n < 3 || strcmp(g_okuri + n - 3, "っ") != 0) {
      Convert();
    }
  }
}

void Flush() {
  char kana[Romaji::kKanaMax] = "";
  g_romaji.Flush(kana);
  Kana(kana);
}

void Letter(char c) {
  char kana[Romaji::kKanaMax];
  const bool used = g_romaji.Feed(c, kana);
  Kana(kana);
  if (used) {
    return;
  }
  const char literal[] = {c, '\0'};
  if (g_state == State::kDirect) {
    Emit(literal);
  } else {
    Append(g_reading, sizeof(g_reading), literal);
  }
}

void Uppercase(char c) {
  const char lower = c - 'A' + 'a';
  if (g_state == State::kDirect) {
    Flush();
    g_state = State::kReading;
    if (c == 'Q') {
      return;
    }
  } else if (g_reading[0] != '\0' && g_okuri_letter == 0) {
    const char* pending = g_romaji.Pending();
    if (pending[0] != '\0' && strcmp(pending, "n") != 0) {
      g_okuri_letter = pending[0];
    } else {
      Flush();
      g_okuri_letter = lower;
    }
  }
  Letter(lower);
}

void Backspace() {
  if (g_romaji.Pending()[0] != '\0') {
    g_romaji.Backspace();
    if (g_romaji.Pending()[0] == '\0' && g_okuri[0] == '\0') {
      DropOkuri();
    }
  } else if (g_okuri_letter != 0) {
    DropOkuri();
  } else {
    size_t n = strlen(g_reading);
    if (n == 0) {
      EndSegment();
      return;
    }
    do {
      --n;
    } while (n > 0 && (static_cast<uint8_t>(g_reading[n]) & 0xc0) == 0x80);
    g_reading[n] = '\0';
  }
}

void Key(const char* key);

// Handles the keys that only mean something while converting.
void ConvertKey(const char* key) {
  const char c = key[1] == '\0' ? key[0] : '\0';
  if (c == ' ') {
    g_index = (g_index + 1) % g_count;
  } else if (c == 'x' && g_index > 0) {
    --g_index;
  } else if (c == '\n') {
    Commit();
  } else if (c == 'x' || c == '\x1b' || c == kCancel || c == '\b') {
    g_romaji.Clear();
    g_state = State::kReading;
  } else {
    Commit();
    Key(key);
  }
}

void Key(const char* key) {
  if (g_state == State::kConvert) {
    ConvertKey(key);
    return;
  }
  const char c = key[1] == '\0' ? key[0] : '\0';
  const bool reading = g_state == State::kReading;
  const bool composing = reading || g_romaji.Pending()[0] != '\0';
  if (composing && (c == '\x1b' || c == kCancel)) {
    g_romaji.Clear();
    EndSegment();
  } else if (composing && c == '\b') {
    if (reading) {
      Backspace();
    } else {
      g_romaji.Backspace();
    }
  } else if (c == 'q') {
    Flush();
    if (reading) {
      // In ▽, q commits the reading in the other kana.
      g_katakana = !g_katakana;
      Commit();
    }
    g_katakana = !g_katakana;
  } else if (c >= 'A' && c <= 'Z') {
    Uppercase(c);
  } else if (reading && c == ' ') {
    Flush();
    if (g_reading[0] == '\0') {
      EndSegment();
    } else if (g_state == State::kReading) {
      Convert();
    }
  } else if (reading && c == '\n') {
    Flush();
    Commit();
  } else if (c > ' ' && c < 0x7f) {
    Letter(c);
  } else {
    Flush();
    if (g_state != State::kDirect) {
      Commit();
    }
    Emit(key);
  }
}

void Preedit(char* out, size_t cap) {
  out[0] = '\0';
  if (g_state == State::kReading) {
    Append(out, cap, "▽");
    AppendKana(out, cap, g_reading, g_katakana);
    if (g_okuri_letter != 0) {
      Append(out, cap, "*");
      AppendKana(out, cap, g_okuri, g_katakana);
    }
  } else if (g_state == State::kConvert) {
    size_t len;
    const char* word = Candidate(g_index, &len);
    Append(out, cap, "▼");
    Append(out, cap, word, len);
    AppendKana(out, cap, g_okuri, g_katakana);
  }
  Append(out, cap, g_romaji.Pending());
}

// After a few candidates one by one, shows them a page at a time.
void Popup(char* out, size_t cap) {
  snprintk(out, cap, "%s", g_notice != nullptr ? g_notice : "");
  if (g_state != State::kConvert || g_index < kInlineCandidates) {
    return;
  }
  const int first = g_index - (g_index - kInlineCandidates) % kListPage;
  for (int i = first; i < g_count && i < first + kListPage; ++i) {
    size_t len;
    const char* word = Candidate(i, &len);
    Append(out, cap, i == g_index ? "[" : " ");
    Append(out, cap, word, len);
    Append(out, cap, i == g_index ? "]" : " ");
  }
  const size_t used = strlen(out);
  snprintk(out + used, cap - used, " %d/%d", g_index + 1, g_count);
}

void Render() {
  Console* console = ReadLineConsole();
  if (console == nullptr) {
    return;
  }
  char preedit[256];
  char popup[512];
  Preedit(preedit, sizeof(preedit));
  Popup(popup, sizeof(popup));
  console->SetOverlay(preedit, popup,
                      !g_enabled ? "" : g_katakana ? "ア" : "あ");
}

}  // namespace

bool ImeEnabled() { return g_enabled; }

void ImeToggle(void (*out)(char)) {
  g_out = out;
  g_notice = nullptr;
  if (g_enabled) {
    Flush();
    Commit();
  }
  g_enabled = !g_enabled;
  g_katakana = false;
  Render();
}

void ImeKey(const char* key, void (*out)(char)) {
  g_out = out;
  g_notice = nullptr;
  Key(key);
  Render();
}
