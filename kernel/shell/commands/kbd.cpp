#include <cstddef>
#include <cstdint>

#include "input/keyboard.hpp"
#include "input/keymap.hpp"
#include "shell/command.hpp"

namespace {

Status CmdKbd(const char* args, Output& out) {
  if (args[0] != '\0' && !KeyboardSetLayout(args)) {
    return UsageError();
  }
  out.Str("layout", KeyboardLayoutName());
  return Ok();
}

const char* NextWord(const char* s, char* word, size_t cap) {
  while (*s == ' ') {
    ++s;
  }
  size_t n = 0;
  while (*s != '\0' && *s != ' ') {
    if (n + 1 >= cap) {
      return nullptr;
    }
    word[n++] = *s++;
  }
  word[n] = '\0';
  return n == 0 ? nullptr : s;
}

bool ParseHex8(const char* s, uint8_t* value) {
  unsigned v = 0;
  if (*s == '\0') {
    return false;
  }
  for (; *s != '\0'; ++s) {
    unsigned d;
    if (*s >= '0' && *s <= '9') {
      d = static_cast<unsigned>(*s - '0');
    } else if (*s >= 'a' && *s <= 'f') {
      d = static_cast<unsigned>(*s - 'a' + 10);
    } else {
      return false;
    }
    v = v * 16 + d;
    if (v > 0xff) {
      return false;
    }
  }
  *value = static_cast<uint8_t>(v);
  return true;
}

Status CmdKbdMap(const char* args, Output& out) {
  char source[8];
  char name[8];
  char code_text[8];
  char shift_text[8];
  const char* rest = NextWord(args, source, sizeof(source));
  rest = rest == nullptr ? nullptr : NextWord(rest, name, sizeof(name));
  rest = rest == nullptr ? nullptr : NextWord(rest, code_text, sizeof(code_text));
  if (rest == nullptr) {
    return UsageError();
  }
  bool shift = false;
  const char* tail = NextWord(rest, shift_text, sizeof(shift_text));
  if (tail != nullptr) {
    shift = StrEq(shift_text, "shift");
    if (!shift || NextWord(tail, shift_text, sizeof(shift_text)) != nullptr) {
      return UsageError();
    }
  }
  const KeyLayout* layout = FindKeyLayout(name);
  uint8_t code;
  if (layout == nullptr || !ParseHex8(code_text, &code)) {
    return UsageError();
  }
  if (StrEq(source, "ps2")) {
    code = Ps2ScancodeToUsage(code);
  } else if (!StrEq(source, "usb")) {
    return UsageError();
  }
  out.Uint("char", static_cast<uint8_t>(KeyLayoutChar(*layout, code, shift)));
  return Ok();
}

const Command kCommands[] = {
    {"kbd", "show or set the keyboard layout", "kbd [us|jp]", CmdKbd},
    {"kbdmap", "map a PS/2 scancode or USB usage with a layout",
     "kbdmap ps2|usb <layout> <hex code> [shift]", CmdKbdMap},
};

}  // namespace

const CommandTable kInputCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
