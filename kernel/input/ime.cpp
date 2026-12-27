#include "input/ime.hpp"

#include <cstring>

#include "graphics/console.hpp"
#include "input/readline.hpp"
#include "input/romaji.hpp"
#include "lib/utf8.hpp"
#include "shell/printk.hpp"

namespace {

bool g_enabled = false;
bool g_katakana = false;
Romaji g_romaji;
void (*g_out)(char);

void Emit(const char* s) {
  for (; *s != '\0'; ++s) {
    g_out(*s);
  }
}

// Appends hiragana to `to` in the current kana mode.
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

void EmitKana(const char* hiragana) {
  char text[64] = "";
  AppendKana(text, sizeof(text), hiragana, g_katakana);
  Emit(text);
}

void Render() {
  Console* console = ReadLineConsole();
  if (console == nullptr) {
    return;
  }
  console->SetOverlay(g_romaji.Pending(), "",
                      !g_enabled ? "" : g_katakana ? "ア" : "あ");
}

void Flush() {
  char kana[Romaji::kKanaMax] = "";
  g_romaji.Flush(kana);
  EmitKana(kana);
}

void Key(const char* key) {
  const char c = key[0];
  const bool single = key[1] == '\0';
  if (single && g_romaji.Pending()[0] != '\0') {
    if (c == '\b') {
      g_romaji.Backspace();
      return;
    }
    if (c == '\x1b' || c == '\x07') {
      g_romaji.Clear();
      return;
    }
  }
  if (single && c == 'q') {
    Flush();
    g_katakana = !g_katakana;
    return;
  }
  if (single && c > ' ' && c < 0x7f) {
    char kana[Romaji::kKanaMax];
    const bool used = g_romaji.Feed(c, kana);
    EmitKana(kana);
    if (!used) {
      Emit(key);
    }
    return;
  }
  Flush();
  Emit(key);
}

}  // namespace

bool ImeEnabled() { return g_enabled; }

void ImeToggle(void (*out)(char)) {
  g_out = out;
  if (g_enabled) {
    Flush();
  }
  g_enabled = !g_enabled;
  g_katakana = false;
  Render();
}

void ImeKey(const char* key, void (*out)(char)) {
  g_out = out;
  Key(key);
  Render();
}
