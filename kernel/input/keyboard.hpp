#pragma once

#include <cstdint>

void InitializeKeyboard();
void SetKeyListener(void (*listener)(char c));
void KeyboardPoll();
const char* KeyboardLayoutName();
bool KeyboardSetLayout(const char* name);
// Delivers one key press: printable characters, Ctrl+letter as 0x01-0x1a,
// Tab, Esc, and navigation keys as VT100 sequences (ESC [ A ...).
void KeyboardEmitUsage(uint8_t usage, bool shift, bool ctrl);
void KeyboardApplyConfig();
