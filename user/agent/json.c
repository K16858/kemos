#include "json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEPTH_MAX 64

static void buf_reserve(Buf* b, size_t extra) {
  if (b->len + extra + 1 <= b->cap) {
    return;
  }
  size_t cap = b->cap == 0 ? 256 : b->cap;
  while (cap < b->len + extra + 1) {
    cap *= 2;
  }
  char* data = realloc(b->data, cap);
  if (data == NULL) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  b->data = data;
  b->cap = cap;
}

void buf_append(Buf* b, const char* s, size_t n) {
  buf_reserve(b, n);
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = '\0';
}

void buf_puts(Buf* b, const char* s) { buf_append(b, s, strlen(s)); }

void buf_putc(Buf* b, char c) { buf_append(b, &c, 1); }

void buf_printf(Buf* b, const char* format, ...) {
  char text[64];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  if (n < 0 || (size_t)n >= sizeof(text)) {
    fputs("agent: buf_printf overflow\n", stderr);
    exit(1);
  }
  buf_append(b, text, (size_t)n);
}

char* buf_take(Buf* b) {
  buf_reserve(b, 0);
  char* data = b->data;
  data[b->len] = '\0';
  b->data = NULL;
  b->len = 0;
  b->cap = 0;
  return data;
}

void buf_free(Buf* b) {
  free(b->data);
  b->data = NULL;
  b->len = b->cap = 0;
}

// sから始まる正しいUTF-8 1文字の長さ。不正なら0
static size_t utf8_length(const unsigned char* s, size_t n) {
  if (s[0] < 0x80) {
    return 1;
  }
  size_t len = s[0] >= 0xf0 ? 4 : s[0] >= 0xe0 ? 3 : s[0] >= 0xc2 ? 2 : 0;
  if (len == 0 || s[0] > 0xf4 || len > n) {
    return 0;
  }
  for (size_t i = 1; i < len; ++i) {
    if ((s[i] & 0xc0) != 0x80) {
      return 0;
    }
  }
  unsigned long cp = len == 2   ? ((s[0] & 0x1fu) << 6) | (s[1] & 0x3fu)
                     : len == 3 ? ((s[0] & 0x0fu) << 12) | ((s[1] & 0x3fu) << 6) | (s[2] & 0x3fu)
                                : ((s[0] & 0x07ul) << 18) | ((s[1] & 0x3ful) << 12) |
                                      ((s[2] & 0x3ful) << 6) | (s[3] & 0x3ful);
  if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10ffff)) ||
      (cp >= 0xd800 && cp < 0xe000)) {
    return 0;
  }
  return len;
}

void buf_json_string(Buf* b, const char* s, size_t n) {
  buf_putc(b, '"');
  for (size_t i = 0; i < n;) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      buf_putc(b, '\\');
      buf_putc(b, (char)c);
    } else if (c == '\n') {
      buf_puts(b, "\\n");
    } else if (c == '\r') {
      buf_puts(b, "\\r");
    } else if (c == '\t') {
      buf_puts(b, "\\t");
    } else if (c < 0x20) {
      buf_printf(b, "\\u%04x", c);
    } else if (c >= 0x80) {
      size_t len = utf8_length((const unsigned char*)s + i, n - i);
      if (len == 0) {
        buf_puts(b, "\\ufffd");
        ++i;
      } else {
        buf_append(b, s + i, len);
        i += len;
      }
      continue;
    } else {
      buf_putc(b, (char)c);
    }
    ++i;
  }
  buf_putc(b, '"');
}

typedef struct {
  const char* p;
  const char* end;
  const char* error;
} Parser;

static void skip_space(Parser* ps) {
  while (ps->p < ps->end &&
         (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) {
    ++ps->p;
  }
}

static int hex4(Parser* ps, unsigned* out) {
  if (ps->end - ps->p < 4) {
    return 0;
  }
  unsigned v = 0;
  for (int i = 0; i < 4; ++i) {
    char c = ps->p[i];
    unsigned d = c >= '0' && c <= '9'   ? (unsigned)(c - '0')
                 : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                 : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10)
                                        : 16;
    if (d == 16) {
      return 0;
    }
    v = v * 16 + d;
  }
  ps->p += 4;
  *out = v;
  return 1;
}

static void put_utf8(Buf* b, unsigned long cp) {
  if (cp < 0x80) {
    buf_putc(b, (char)cp);
  } else if (cp < 0x800) {
    buf_putc(b, (char)(0xc0 | (cp >> 6)));
    buf_putc(b, (char)(0x80 | (cp & 0x3f)));
  } else if (cp < 0x10000) {
    buf_putc(b, (char)(0xe0 | (cp >> 12)));
    buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3f)));
    buf_putc(b, (char)(0x80 | (cp & 0x3f)));
  } else {
    buf_putc(b, (char)(0xf0 | (cp >> 18)));
    buf_putc(b, (char)(0x80 | ((cp >> 12) & 0x3f)));
    buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3f)));
    buf_putc(b, (char)(0x80 | (cp & 0x3f)));
  }
}

// '"' の次から読み、閉じ'"'の次まで進める
static int parse_string(Parser* ps, Buf* out) {
  for (;;) {
    if (ps->p >= ps->end) {
      ps->error = "unterminated string";
      return 0;
    }
    unsigned char c = (unsigned char)*ps->p++;
    if (c == '"') {
      return 1;
    }
    if (c < 0x20) {
      ps->error = "control character in string";
      return 0;
    }
    if (c != '\\') {
      buf_putc(out, (char)c);
      continue;
    }
    if (ps->p >= ps->end) {
      ps->error = "unterminated string";
      return 0;
    }
    char e = *ps->p++;
    switch (e) {
      case '"': case '\\': case '/': buf_putc(out, e); break;
      case 'b': buf_putc(out, '\b'); break;
      case 'f': buf_putc(out, '\f'); break;
      case 'n': buf_putc(out, '\n'); break;
      case 'r': buf_putc(out, '\r'); break;
      case 't': buf_putc(out, '\t'); break;
      case 'u': {
        unsigned cp;
        if (!hex4(ps, &cp)) {
          ps->error = "bad \\u escape";
          return 0;
        }
        if (cp >= 0xd800 && cp < 0xdc00) {
          unsigned low;
          if (ps->end - ps->p < 2 || ps->p[0] != '\\' || ps->p[1] != 'u') {
            ps->error = "lone surrogate";
            return 0;
          }
          ps->p += 2;
          if (!hex4(ps, &low) || low < 0xdc00 || low >= 0xe000) {
            ps->error = "bad surrogate pair";
            return 0;
          }
          put_utf8(out, 0x10000ul + ((unsigned long)(cp - 0xd800) << 10) + (low - 0xdc00));
        } else if (cp >= 0xdc00 && cp < 0xe000) {
          ps->error = "lone surrogate";
          return 0;
        } else {
          put_utf8(out, cp);
        }
        break;
      }
      default:
        ps->error = "bad escape";
        return 0;
    }
  }
}

static Json* node_new(JsonType type, const char* raw) {
  Json* v = calloc(1, sizeof(Json));
  if (v == NULL) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  v->type = type;
  v->raw = raw;
  return v;
}

static void add_item(Json* parent, char* key, Json* child) {
  int n = parent->count + 1;
  parent->items = realloc(parent->items, (size_t)n * sizeof(Json*));
  if (parent->type == JSON_OBJECT) {
    parent->keys = realloc(parent->keys, (size_t)n * sizeof(char*));
    parent->keys[n - 1] = key;
  }
  if (parent->items == NULL || (parent->type == JSON_OBJECT && parent->keys == NULL)) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  parent->items[n - 1] = child;
  parent->count = n;
}

static Json* parse_value(Parser* ps, int depth);

static int starts_with(Parser* ps, const char* word) {
  size_t n = strlen(word);
  if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0) {
    return 0;
  }
  ps->p += n;
  return 1;
}

static Json* parse_container(Parser* ps, int depth, int is_object) {
  Json* v = node_new(is_object ? JSON_OBJECT : JSON_ARRAY, ps->p - 1);
  char close = is_object ? '}' : ']';
  skip_space(ps);
  if (ps->p < ps->end && *ps->p == close) {
    ++ps->p;
    v->raw_len = (size_t)(ps->p - v->raw);
    return v;
  }
  for (;;) {
    char* key = NULL;
    skip_space(ps);
    if (is_object) {
      if (ps->p >= ps->end || *ps->p != '"') {
        ps->error = "expected object key";
        break;
      }
      ++ps->p;
      Buf k = {0};
      int ok = parse_string(ps, &k);
      key = buf_take(&k);
      if (!ok) {
        free(key);
        break;
      }
      skip_space(ps);
      if (ps->p >= ps->end || *ps->p != ':') {
        ps->error = "expected ':'";
        free(key);
        break;
      }
      ++ps->p;
    }
    Json* child = parse_value(ps, depth + 1);
    if (child == NULL) {
      free(key);
      break;
    }
    add_item(v, key, child);
    skip_space(ps);
    if (ps->p < ps->end && *ps->p == ',') {
      ++ps->p;
      continue;
    }
    if (ps->p < ps->end && *ps->p == close) {
      ++ps->p;
      v->raw_len = (size_t)(ps->p - v->raw);
      return v;
    }
    ps->error = "expected ',' or closing bracket";
    break;
  }
  json_free(v);
  return NULL;
}

static Json* parse_value(Parser* ps, int depth) {
  if (depth > DEPTH_MAX) {
    ps->error = "nesting too deep";
    return NULL;
  }
  skip_space(ps);
  if (ps->p >= ps->end) {
    ps->error = "unexpected end";
    return NULL;
  }
  const char* start = ps->p;
  char c = *ps->p;
  Json* v;
  if (c == '{' || c == '[') {
    ++ps->p;
    return parse_container(ps, depth, c == '{');
  }
  if (c == '"') {
    ++ps->p;
    Buf s = {0};
    if (!parse_string(ps, &s)) {
      buf_free(&s);
      return NULL;
    }
    v = node_new(JSON_STRING, start);
    v->str_len = s.len;
    v->str = buf_take(&s);
  } else if (starts_with(ps, "true") || starts_with(ps, "false")) {
    v = node_new(JSON_BOOL, start);
  } else if (starts_with(ps, "null")) {
    v = node_new(JSON_NULL, start);
  } else if (c == '-' || (c >= '0' && c <= '9')) {
    while (ps->p < ps->end && strchr("+-.eE0123456789", *ps->p) != NULL) {
      ++ps->p;
    }
    v = node_new(JSON_NUMBER, start);
    v->str_len = (size_t)(ps->p - start);
    v->str = malloc(v->str_len + 1);
    if (v->str == NULL) {
      fputs("agent: out of memory\n", stderr);
      exit(1);
    }
    memcpy(v->str, start, v->str_len);
    v->str[v->str_len] = '\0';
  } else {
    ps->error = "unexpected character";
    return NULL;
  }
  v->raw_len = (size_t)(ps->p - start);
  return v;
}

const char* json_parse(const char* text, size_t len, Json** out) {
  Parser ps = {text, text + len, NULL};
  Json* v = parse_value(&ps, 0);
  if (v != NULL) {
    skip_space(&ps);
    if (ps.p != ps.end) {
      json_free(v);
      return "trailing data";
    }
    *out = v;
    return NULL;
  }
  return ps.error;
}

void json_free(Json* v) {
  if (v == NULL) {
    return;
  }
  for (int i = 0; i < v->count; ++i) {
    json_free(v->items[i]);
    if (v->keys != NULL) {
      free(v->keys[i]);
    }
  }
  free(v->items);
  free(v->keys);
  free(v->str);
  free(v);
}

const Json* json_get(const Json* obj, const char* key) {
  if (obj == NULL || obj->type != JSON_OBJECT) {
    return NULL;
  }
  for (int i = 0; i < obj->count; ++i) {
    if (strcmp(obj->keys[i], key) == 0) {
      return obj->items[i];
    }
  }
  return NULL;
}

const Json* json_at(const Json* arr, int index) {
  if (arr == NULL || arr->type != JSON_ARRAY || index < 0 || index >= arr->count) {
    return NULL;
  }
  return arr->items[index];
}

const char* json_string(const Json* v, const char* fallback) {
  return v != NULL && v->type == JSON_STRING ? v->str : fallback;
}

long json_int(const Json* v, long fallback) {
  return v != NULL && v->type == JSON_NUMBER ? strtol(v->str, NULL, 10) : fallback;
}
