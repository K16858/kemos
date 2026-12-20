#pragma once

#include <stddef.h>

typedef struct {
  char* data;
  size_t len;
  size_t cap;
} Buf;

void buf_append(Buf* b, const char* s, size_t n);
void buf_puts(Buf* b, const char* s);
void buf_putc(Buf* b, char c);
void buf_printf(Buf* b, const char* format, ...)
    __attribute__((format(printf, 2, 3)));
// NUL終端して取り出す。以後bufは空
char* buf_take(Buf* b);
void buf_free(Buf* b);
// JSON文字列リテラルとして追記する。不正なUTF-8は U+FFFD に置き換える
void buf_json_string(Buf* b, const char* s, size_t n);

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

// 解析結果。rawは元の文書内の該当部分(元の文書が生きている間だけ有効)
typedef struct Json {
  JsonType type;
  // JSON_STRING: デコード済みの文字列、JSON_NUMBER: 数字の並び
  char* str;
  size_t str_len;
  const char* raw;
  size_t raw_len;
  int count;
  char** keys;
  struct Json** items;
} Json;

// 成功ならNULL、失敗なら理由
const char* json_parse(const char* text, size_t len, Json** out);
void json_free(Json* v);
const Json* json_get(const Json* obj, const char* key);
const Json* json_at(const Json* arr, int index);
// 型が違う・NULLなら代替値
const char* json_string(const Json* v, const char* fallback);
long json_int(const Json* v, long fallback);
