#include "input/keymap.hpp"

#include <cstddef>

#include "shell/command.hpp"

namespace {

const KeyLayout kLayouts[] = {
    {"us",
     "abcdefghijklmnopqrstuvwxyz1234567890\n\0\b\0 -=[]\\\\;'`,./",
     "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\0\b\0 _+{}||:\"~<>?",
     {0, 0},
     {0, 0}},
    {"jp",
     "abcdefghijklmnopqrstuvwxyz1234567890\n\0\b\0 -^@[\0];:\0,./",
     "ABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$%&'()\0\n\0\b\0 =~`{\0}+*\0<>?",
     {'\\', '_'},
     {'\\', '|'}},
};

constexpr char kKeypadChars[] = "/*-+\n1234567890.";

constexpr uint8_t kPs2Usage[0x54] = {
    0x00, 0x29, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
    0x2d, 0x2e, 0x2a, 0x2b, 0x14, 0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c,
    0x12, 0x13, 0x2f, 0x30, 0x28, 0x00, 0x04, 0x16, 0x07, 0x09, 0x0a, 0x0b,
    0x0d, 0x0e, 0x0f, 0x33, 0x34, 0x35, 0x00, 0x32, 0x1d, 0x1b, 0x06, 0x19,
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0x00, 0x55, 0x00, 0x2c,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x53,
    0x00, 0x5f, 0x60, 0x61, 0x56, 0x5c, 0x5d, 0x5e, 0x57, 0x59, 0x5a, 0x5b,
    0x62, 0x63,
};

}  // namespace

const KeyLayout* FindKeyLayout(const char* name) {
  for (const KeyLayout& layout : kLayouts) {
    if (StrEq(name, layout.name)) {
      return &layout;
    }
  }
  return nullptr;
}

const KeyLayout& DefaultKeyLayout() { return kLayouts[0]; }

char KeyLayoutChar(const KeyLayout& layout, uint8_t usage, bool shift) {
  if (usage == kUsageInternational1) {
    return layout.ro[shift];
  }
  if (usage == kUsageInternational3) {
    return layout.yen[shift];
  }
  if (usage >= kUsageKeypadFirst && usage <= kUsageKeypadLast) {
    return kKeypadChars[usage - kUsageKeypadFirst];
  }
  if (usage < kUsageFirst || usage > kUsageLast) {
    return 0;
  }
  return (shift ? layout.shifted : layout.normal)[usage - kUsageFirst];
}

uint8_t Ps2ScancodeToUsage(uint8_t scancode) {
  if (scancode < sizeof(kPs2Usage)) {
    return kPs2Usage[scancode];
  }
  switch (scancode) {
    case 0x73:
      return kUsageInternational1;
    case 0x7d:
      return kUsageInternational3;
    default:
      return 0;
  }
}
