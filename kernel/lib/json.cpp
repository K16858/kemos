#include "lib/json.hpp"

namespace {

struct Parser {
  const char* begin;
  const char* p;
  const char* end;
  JsonArena* arena;
  const char* error;
  const char* error_at;
};

void* Alloc(Parser& s, size_t n) {
  const size_t aligned = (s.arena->used + 7) & ~static_cast<size_t>(7);
  if (aligned > s.arena->cap || n > s.arena->cap - aligned) {
    return nullptr;
  }
  s.arena->used = aligned + n;
  return s.arena->buf + aligned;
}

bool Fail(Parser& s, const char* message) {
  if (s.error == nullptr) {
    s.error = message;
    s.error_at = s.p;
  }
  return false;
}

void SkipSpace(Parser& s) {
  while (s.p < s.end &&
         (*s.p == ' ' || *s.p == '\t' || *s.p == '\n' || *s.p == '\r')) {
    ++s.p;
  }
}

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

bool Hex4(Parser& s, uint32_t* out) {
  if (s.end - s.p < 4) {
    return Fail(s, "bad \\u escape");
  }
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    const char c = s.p[i];
    uint32_t d;
    if (IsDigit(c)) {
      d = static_cast<uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      d = static_cast<uint32_t>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      d = static_cast<uint32_t>(c - 'A' + 10);
    } else {
      return Fail(s, "bad \\u escape");
    }
    v = v << 4 | d;
  }
  s.p += 4;
  *out = v;
  return true;
}

size_t EncodeUtf8(uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xc0 | cp >> 6);
    out[1] = static_cast<char>(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xe0 | cp >> 12);
    out[1] = static_cast<char>(0x80 | (cp >> 6 & 0x3f));
    out[2] = static_cast<char>(0x80 | (cp & 0x3f));
    return 3;
  }
  out[0] = static_cast<char>(0xf0 | cp >> 18);
  out[1] = static_cast<char>(0x80 | (cp >> 12 & 0x3f));
  out[2] = static_cast<char>(0x80 | (cp >> 6 & 0x3f));
  out[3] = static_cast<char>(0x80 | (cp & 0x3f));
  return 4;
}

// Parses a string starting at the opening quote. The unescaped form is never
// longer than the source, so the arena slot is sized by a scan for the end.
bool ParseString(Parser& s, const char** str, uint32_t* len) {
  const char* scan = s.p + 1;
  while (scan < s.end && *scan != '"') {
    scan += *scan == '\\' ? 2 : 1;
  }
  if (scan >= s.end) {
    return Fail(s, "unterminated string");
  }
  char* out = static_cast<char*>(Alloc(s, static_cast<size_t>(scan - s.p)));
  if (out == nullptr) {
    return Fail(s, "document too large");
  }
  size_t n = 0;
  ++s.p;
  while (s.p < s.end && *s.p != '"') {
    const unsigned char c = static_cast<unsigned char>(*s.p);
    if (c < 0x20) {
      return Fail(s, "control character in string");
    }
    if (c != '\\') {
      out[n++] = *s.p++;
      continue;
    }
    ++s.p;
    const char e = *s.p++;
    switch (e) {
      case '"': case '\\': case '/':
        out[n++] = e;
        break;
      case 'b': out[n++] = '\b'; break;
      case 'f': out[n++] = '\f'; break;
      case 'n': out[n++] = '\n'; break;
      case 'r': out[n++] = '\r'; break;
      case 't': out[n++] = '\t'; break;
      case 'u': {
        uint32_t cp;
        if (!Hex4(s, &cp)) {
          return false;
        }
        if (cp >= 0xdc00 && cp <= 0xdfff) {
          return Fail(s, "lone low surrogate");
        }
        if (cp >= 0xd800 && cp <= 0xdbff) {
          uint32_t low;
          if (s.end - s.p < 2 || s.p[0] != '\\' || s.p[1] != 'u') {
            return Fail(s, "lone high surrogate");
          }
          s.p += 2;
          if (!Hex4(s, &low)) {
            return false;
          }
          if (low < 0xdc00 || low > 0xdfff) {
            return Fail(s, "lone high surrogate");
          }
          cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        }
        n += EncodeUtf8(cp, out + n);
        break;
      }
      default:
        --s.p;
        return Fail(s, "bad escape");
    }
  }
  out[n] = '\0';
  ++s.p;
  *str = out;
  *len = static_cast<uint32_t>(n);
  return true;
}

bool ParseNumber(Parser& s, JsonValue* v) {
  const char* start = s.p;
  bool integer = true;
  bool negative = false;
  if (s.p < s.end && *s.p == '-') {
    negative = true;
    ++s.p;
  }
  if (s.p >= s.end || !IsDigit(*s.p)) {
    return Fail(s, "bad number");
  }
  if (*s.p == '0' && s.p + 1 < s.end && IsDigit(s.p[1])) {
    return Fail(s, "leading zero");
  }
  uint64_t magnitude = 0;
  bool overflow = false;
  while (s.p < s.end && IsDigit(*s.p)) {
    const uint64_t d = static_cast<uint64_t>(*s.p - '0');
    if (magnitude > (UINT64_MAX - d) / 10) {
      overflow = true;
    } else {
      magnitude = magnitude * 10 + d;
    }
    ++s.p;
  }
  if (s.p < s.end && *s.p == '.') {
    integer = false;
    ++s.p;
    if (s.p >= s.end || !IsDigit(*s.p)) {
      return Fail(s, "bad number");
    }
    while (s.p < s.end && IsDigit(*s.p)) {
      ++s.p;
    }
  }
  if (s.p < s.end && (*s.p == 'e' || *s.p == 'E')) {
    integer = false;
    ++s.p;
    if (s.p < s.end && (*s.p == '+' || *s.p == '-')) {
      ++s.p;
    }
    if (s.p >= s.end || !IsDigit(*s.p)) {
      return Fail(s, "bad number");
    }
    while (s.p < s.end && IsDigit(*s.p)) {
      ++s.p;
    }
  }
  const uint64_t limit = static_cast<uint64_t>(INT64_MAX) + (negative ? 1 : 0);
  v->type = JsonType::kNumber;
  v->is_integer = integer && !overflow && magnitude <= limit;
  if (v->is_integer) {
    v->integer = negative ? static_cast<int64_t>(0 - magnitude)
                          : static_cast<int64_t>(magnitude);
  }
  char* text = static_cast<char*>(Alloc(s, static_cast<size_t>(s.p - start) + 1));
  if (text == nullptr) {
    return Fail(s, "document too large");
  }
  for (const char* c = start; c < s.p; ++c) {
    text[c - start] = *c;
  }
  text[s.p - start] = '\0';
  v->str = text;
  v->len = static_cast<uint32_t>(s.p - start);
  return true;
}

bool Literal(Parser& s, const char* word, size_t n) {
  if (static_cast<size_t>(s.end - s.p) < n) {
    return Fail(s, "bad literal");
  }
  for (size_t i = 0; i < n; ++i) {
    if (s.p[i] != word[i]) {
      return Fail(s, "bad literal");
    }
  }
  s.p += n;
  return true;
}

JsonValue* ParseValue(Parser& s, int depth);

// Parses elements or members until `close`; the opening bracket is consumed.
bool ParseContainer(Parser& s, JsonValue* v, int depth, char close) {
  const bool object = close == '}';
  JsonValue* last = nullptr;
  SkipSpace(s);
  if (s.p < s.end && *s.p == close) {
    ++s.p;
    return true;
  }
  for (;;) {
    SkipSpace(s);
    const char* key = nullptr;
    uint32_t key_len = 0;
    if (object) {
      if (s.p >= s.end || *s.p != '"') {
        return Fail(s, "expected object key");
      }
      if (!ParseString(s, &key, &key_len)) {
        return false;
      }
      SkipSpace(s);
      if (s.p >= s.end || *s.p != ':') {
        return Fail(s, "expected ':'");
      }
      ++s.p;
    }
    JsonValue* item = ParseValue(s, depth + 1);
    if (item == nullptr) {
      return false;
    }
    item->key = key;
    item->key_len = key_len;
    if (last == nullptr) {
      v->first = item;
    } else {
      last->next = item;
    }
    last = item;
    ++v->count;
    SkipSpace(s);
    if (s.p < s.end && *s.p == ',') {
      ++s.p;
      continue;
    }
    if (s.p < s.end && *s.p == close) {
      ++s.p;
      return true;
    }
    return Fail(s, object ? "expected ',' or '}'" : "expected ',' or ']'");
  }
}

JsonValue* ParseValue(Parser& s, int depth) {
  if (depth > kJsonMaxDepth) {
    Fail(s, "nesting too deep");
    return nullptr;
  }
  SkipSpace(s);
  if (s.p >= s.end) {
    Fail(s, "unexpected end of input");
    return nullptr;
  }
  JsonValue* v = static_cast<JsonValue*>(Alloc(s, sizeof(JsonValue)));
  if (v == nullptr) {
    Fail(s, "document too large");
    return nullptr;
  }
  *v = {};
  bool ok;
  const char c = *s.p;
  if (c == '{' || c == '[') {
    v->type = c == '{' ? JsonType::kObject : JsonType::kArray;
    ++s.p;
    ok = ParseContainer(s, v, depth, c == '{' ? '}' : ']');
  } else if (c == '"') {
    v->type = JsonType::kString;
    ok = ParseString(s, &v->str, &v->len);
  } else if (c == 't') {
    v->type = JsonType::kBool;
    v->boolean = true;
    ok = Literal(s, "true", 4);
  } else if (c == 'f') {
    v->type = JsonType::kBool;
    ok = Literal(s, "false", 5);
  } else if (c == 'n') {
    ok = Literal(s, "null", 4);
  } else {
    ok = ParseNumber(s, v);
  }
  return ok ? v : nullptr;
}

bool KeyEquals(const JsonValue* v, const char* key, size_t len) {
  if (v->key_len != len) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    if (v->key[i] != key[i]) {
      return false;
    }
  }
  return true;
}

}  // namespace

const JsonValue* JsonParse(const char* text, size_t len, JsonArena& arena,
                           JsonError& error) {
  Parser s = {text, text, text + len, &arena, nullptr, nullptr};
  const JsonValue* root = nullptr;
  if (len > kJsonMaxInput) {
    s.error = "input too large";
    s.error_at = text;
  } else {
    root = ParseValue(s, 1);
    if (root != nullptr) {
      SkipSpace(s);
      if (s.p != s.end) {
        Fail(s, "trailing characters");
        root = nullptr;
      }
    }
  }
  if (root == nullptr) {
    error = {s.error, static_cast<size_t>(s.error_at - text)};
  }
  return root;
}

const JsonValue* JsonGet(const JsonValue* doc, const char* path) {
  const JsonValue* v = doc;
  while (v != nullptr) {
    size_t n = 0;
    while (path[n] != '\0' && path[n] != '.') {
      ++n;
    }
    if (n == 0) {
      return nullptr;
    }
    const JsonValue* child = nullptr;
    if (v->type == JsonType::kArray) {
      size_t index = 0;
      bool numeric = true;
      for (size_t i = 0; i < n; ++i) {
        numeric &= IsDigit(path[i]);
        index = index * 10 + static_cast<size_t>(path[i] - '0');
        if (index > v->count) {
          break;
        }
      }
      if (!numeric) {
        return nullptr;
      }
      child = v->first;
      for (; child != nullptr && index > 0; --index) {
        child = child->next;
      }
    } else if (v->type == JsonType::kObject) {
      for (child = v->first; child != nullptr; child = child->next) {
        if (KeyEquals(child, path, n)) {
          break;
        }
      }
    }
    v = child;
    if (path[n] == '\0') {
      return v;
    }
    path += n + 1;
  }
  return nullptr;
}

const char* JsonString(const JsonValue* value) {
  return value != nullptr && value->type == JsonType::kString ? value->str
                                                              : nullptr;
}

bool JsonInteger(const JsonValue* value, int64_t* out) {
  if (value == nullptr || value->type != JsonType::kNumber ||
      !value->is_integer) {
    return false;
  }
  *out = value->integer;
  return true;
}

bool JsonQuote(const char* s, char* out, size_t cap, size_t* pos) {
  static const char kHex[] = "0123456789abcdef";
  size_t n = *pos;
  if (n >= cap) {
    return false;
  }
  out[n++] = '"';
  for (; *s != '\0'; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    char escaped[6];
    size_t len = 0;
    if (c == '"' || c == '\\') {
      escaped[len++] = '\\';
      escaped[len++] = static_cast<char>(c);
    } else if (c == '\n' || c == '\r' || c == '\t') {
      escaped[len++] = '\\';
      escaped[len++] = c == '\n' ? 'n' : c == '\r' ? 'r' : 't';
    } else if (c < 0x20) {
      escaped[len++] = '\\';
      escaped[len++] = 'u';
      escaped[len++] = '0';
      escaped[len++] = '0';
      escaped[len++] = kHex[c >> 4];
      escaped[len++] = kHex[c & 0xf];
    } else {
      escaped[len++] = static_cast<char>(c);
    }
    if (len > cap - n) {
      return false;
    }
    for (size_t i = 0; i < len; ++i) {
      out[n++] = escaped[i];
    }
  }
  if (n >= cap) {
    return false;
  }
  out[n++] = '"';
  *pos = n;
  return true;
}
