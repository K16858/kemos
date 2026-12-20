#pragma once

#include <stddef.h>

typedef struct {
  int tls;
  char host[128];
  unsigned port;
  // 末尾の'/'を除いたパス接頭辞(空もある)
  char prefix[192];
} Url;

// "http[s]://host[:port][/prefix]"。成功ならNULL、失敗なら理由
const char* url_parse(const char* text, Url* url);

typedef struct {
  int status;
  char* body;
  size_t body_len;
} HttpResponse;

// headersはNULL終端の"Name: value"の配列。成功ならNULL(bodyは呼び出し側がfree)、失敗なら理由
const char* http_post(const Url* base, const char* path, const char* const* headers,
                      const char* body, size_t body_len, HttpResponse* out);
