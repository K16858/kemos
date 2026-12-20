#pragma once

#include "http.h"

typedef enum { PROVIDER_CLAUDE, PROVIDER_OPENAI, PROVIDER_GEMINI, PROVIDER_COMPAT } Provider;

typedef struct {
  Provider provider;
  char* model;
  Url endpoint;
  char* api_key;
  long max_tokens;
  int approval_required;
} Config;

// pathがNULLならカーネルのconfig_get、あればそのファイルから読む。必須キーがすべて設定されていなければ、キー名を含む理由を返す。成功ならNULL
const char* config_load(const char* path, Config* cfg);
const char* provider_name(Provider provider);
