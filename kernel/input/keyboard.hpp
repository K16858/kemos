#pragma once

#include <cstdint>

void InitializeKeyboard();
void SetKeyListener(void (*listener)(char c));
void KeyboardPoll();
void KeyboardInjectChar(char c);
const char* KeyboardLayoutName();
bool KeyboardSetLayout(const char* name);
char KeyboardUsageChar(uint8_t usage, bool shift);
void KeyboardApplyConfig();
