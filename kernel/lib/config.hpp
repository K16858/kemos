#pragma once

#include <cstddef>

// /etc/kemos.conf: one key=value per line. Blank lines and lines starting with
// '#' are skipped; whitespace around the key and the value is trimmed; values
// are taken literally (no quotes or escapes). The file is read on every call
// (no cache), so edits take effect immediately.
//
// Values may be secrets (anthropic_api_key): copy them only into the caller's
// buffer, and never print or log them.
constexpr const char* kConfigPath = "/etc/kemos.conf";
constexpr size_t kConfigMaxBytes = 4096;

enum class ConfigStatus {
  kOk,
  kNoFile,
  kIo,
  kTooLarge,
  kNoMemory,
  kMalformed,  // a line without '=' or with an empty key
  kMissing,    // ConfigGet: the key is not in the file
  kTooLong,    // ConfigGet: the value does not fit the buffer
};

const char* ConfigStatusMessage(ConfigStatus status);

// Task context only. Copies the value of `key` (NUL-terminated) into `value`
// of capacity `cap`. The last occurrence of a key wins.
ConfigStatus ConfigGet(const char* key, char* value, size_t cap);

// Task context only. Calls visit(ctx, key) for every key, in file order. Values
// are not exposed.
ConfigStatus ConfigKeys(void (*visit)(void* ctx, const char* key), void* ctx);
