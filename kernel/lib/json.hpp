#pragma once

#include <cstddef>
#include <cstdint>

constexpr int kJsonMaxDepth = 16;
constexpr size_t kJsonMaxInput = 1 << 20;

enum class JsonType : uint8_t { kNull, kBool, kNumber, kString, kArray, kObject };

// Nodes and strings live in the caller's arena; nothing is freed individually.
struct JsonArena {
  uint8_t* buf;
  size_t cap;
  size_t used;
};

struct JsonValue {
  JsonType type;
  bool boolean;
  // kNumber: integer is valid when is_integer (no fraction/exponent, fits in
  // int64); the literal text is always in str/len. There is no floating point.
  bool is_integer;
  int64_t integer;
  // kString: unescaped UTF-8, NUL-terminated (len excludes the NUL; \u0000
  // can put NULs inside). kNumber: the literal text.
  const char* str;
  uint32_t len;
  // Array elements and object members, in source order.
  JsonValue* first;
  JsonValue* next;
  uint32_t count;
  // Set on object members.
  const char* key;
  uint32_t key_len;
};

struct JsonError {
  const char* message;
  size_t offset;
};

// Parses one complete document (RFC 8259; trailing whitespace only). Rejects
// nesting deeper than kJsonMaxDepth, input over kJsonMaxInput, leading zeros,
// lone surrogates and control characters in strings. UTF-8 in strings is not
// validated. Returns the root or nullptr with `error` filled in.
const JsonValue* JsonParse(const char* text, size_t len, JsonArena& arena,
                           JsonError& error);

// Dotted path lookup: "content.0.text". A segment indexes an array when it is
// all digits and the node is an array, otherwise it is an object key (the
// first member with that key). Returns nullptr when absent or on a type
// mismatch. Keys containing '.' cannot be addressed.
const JsonValue* JsonGet(const JsonValue* doc, const char* path);

// nullptr unless the value is a string / an integer number.
const char* JsonString(const JsonValue* value);
bool JsonInteger(const JsonValue* value, int64_t* out);

// Appends `s` as a quoted JSON string (same escaping as Output) at out[*pos]
// and advances *pos; the result is not NUL-terminated. False when it does not
// fit in `cap`. UTF-8 bytes are passed through.
bool JsonQuote(const char* s, char* out, size_t cap, size_t* pos);
