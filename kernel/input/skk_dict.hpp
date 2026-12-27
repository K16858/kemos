#pragma once

#include <cstddef>

constexpr const char* kSkkDictionaryPath = "/lib/skk.dic";

// Loads the dictionary (scripts/make_skk.py) unless it is already in memory.
// Task context only.
bool SkkLoad();
// The candidates of `reading` as "first/second/...", *len bytes long, or
// nullptr. Only call after SkkLoad succeeded.
const char* SkkLookup(const char* reading, size_t* len);
