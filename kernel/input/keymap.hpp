#pragma once

#include <cstdint>

constexpr uint8_t kUsageFirst = 0x04;
constexpr uint8_t kUsageLast = 0x38;
constexpr uint8_t kUsageEscape = 0x29;
constexpr uint8_t kUsageTab = 0x2b;
constexpr uint8_t kUsageSpace = 0x2c;
constexpr uint8_t kUsageGrave = 0x35;
constexpr uint8_t kUsageNumLock = 0x53;
constexpr uint8_t kUsageKeypadFirst = 0x54;
constexpr uint8_t kUsageKeypadLast = 0x63;
constexpr uint8_t kUsageInternational1 = 0x87;
constexpr uint8_t kUsageInternational3 = 0x89;

struct KeyLayout {
  const char* name;
  char normal[kUsageLast - kUsageFirst + 2];
  char shifted[kUsageLast - kUsageFirst + 2];
  char ro[2];
  char yen[2];
};

const KeyLayout* FindKeyLayout(const char* name);
const KeyLayout& DefaultKeyLayout();

// Character for a HID usage id (0 = none).
char KeyLayoutChar(const KeyLayout& layout, uint8_t usage, bool shift);

// HID usage id of a PS/2 set 1 make code (0 = unmapped).
uint8_t Ps2ScancodeToUsage(uint8_t scancode);
