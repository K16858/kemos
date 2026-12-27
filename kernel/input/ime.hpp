#pragma once

// Japanese input between the keyboard and its listener: romaji to kana, with
// the uncommitted text shown over the console. The caller serialises calls.
bool ImeEnabled();
void ImeToggle(void (*out)(char));
// `key` is the byte string one key press produces. Only call while enabled.
void ImeKey(const char* key, void (*out)(char));
