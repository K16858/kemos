#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ulib.h"

#define CONFIG_MAX 4096
#define VALUE_MAX 512

static char g_error[160];

static const char* fail(const char* format, const char* a) {
  snprintf(g_error, sizeof(g_error), format, a);
  return g_error;
}

static int is_blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

// 最後に現れたkeyの値(前後の空白を除く)のコピー。無ければNULL
static char* find_value(const char* text, const char* key) {
  const char* found = NULL;
  size_t found_len = 0;
  size_t key_len = strlen(key);
  for (const char* line = text; *line != '\0';) {
    const char* eol = strchr(line, '\n');
    const char* end = eol != NULL ? eol : line + strlen(line);
    const char* p = line;
    while (p < end && is_blank(*p)) {
      ++p;
    }
    if ((size_t)(end - p) >= key_len && strncmp(p, key, key_len) == 0) {
      p += key_len;
      while (p < end && is_blank(*p)) {
        ++p;
      }
      if (p < end && *p == '=') {
        ++p;
        while (p < end && is_blank(*p)) {
          ++p;
        }
        const char* stop = end;
        while (stop > p && is_blank(stop[-1])) {
          --stop;
        }
        found = p;
        found_len = (size_t)(stop - p);
      }
    }
    line = eol != NULL ? eol + 1 : end;
  }
  if (found == NULL) {
    return NULL;
  }
  char* value = malloc(found_len + 1);
  if (value == NULL) {
    return NULL;
  }
  memcpy(value, found, found_len);
  value[found_len] = '\0';
  return value;
}

const char* provider_name(Provider provider) {
  switch (provider) {
    case PROVIDER_CLAUDE: return "claude";
    case PROVIDER_OPENAI: return "openai";
    case PROVIDER_GEMINI: return "gemini";
    case PROVIDER_COMPAT: return "openai_compat";
  }
  return "";
}

// textがNULLならカーネルから、そうでなければtextから取る
static char* get_value(const char* text, const char* key) {
  if (text != NULL) {
    return find_value(text, key);
  }
  char* value = malloc(VALUE_MAX);
  if (value != NULL && config_get(key, value, VALUE_MAX) < 0) {
    free(value);
    return NULL;
  }
  return value;
}

static char* required(const char* text, const char* key, const char** error) {
  char* value = get_value(text, key);
  if (value == NULL && *error == NULL) {
    *error = fail("%s is not set", key);
  }
  return value;
}

static const char* read_file(const char* path, char** text) {
  FILE* f = fopen(path, "r");
  if (f == NULL) {
    return fail("cannot read %s", path);
  }
  *text = malloc(CONFIG_MAX + 1);
  if (*text == NULL) {
    fclose(f);
    return "out of memory";
  }
  size_t n = fread(*text, 1, CONFIG_MAX + 1, f);
  fclose(f);
  if (n > CONFIG_MAX) {
    free(*text);
    return fail("%s is too large", path);
  }
  (*text)[n] = '\0';
  return NULL;
}

const char* config_load(const char* path, Config* cfg) {
  char* text = NULL;
  char probe[VALUE_MAX];
  if (path != NULL) {
    const char* read_error = read_file(path, &text);
    if (read_error != NULL) {
      return read_error;
    }
  } else if (config_get("ai_provider", probe, sizeof(probe)) == -EACCES) {
    return "the config is only available to the agent started from the console";
  }

  const char* error = NULL;
  char* provider = required(text, "ai_provider", &error);
  char* model = required(text, "ai_model", &error);
  char* endpoint = required(text, "ai_endpoint", &error);
  char* api_key = required(text, "ai_api_key", &error);
  char* max_tokens = required(text, "ai_max_tokens", &error);
  char* approval = required(text, "ai_tool_approval", &error);
  if (error == NULL) {
    if (strcmp(provider, "claude") == 0) {
      cfg->provider = PROVIDER_CLAUDE;
    } else if (strcmp(provider, "openai") == 0) {
      cfg->provider = PROVIDER_OPENAI;
    } else if (strcmp(provider, "gemini") == 0) {
      cfg->provider = PROVIDER_GEMINI;
    } else if (strcmp(provider, "openai_compat") == 0) {
      cfg->provider = PROVIDER_COMPAT;
    } else {
      error = "ai_provider must be claude, openai, gemini or openai_compat";
    }
  }
  if (error == NULL && model[0] == '\0') {
    error = "ai_model is empty";
  }
  if (error == NULL && api_key[0] == '\0' && cfg->provider != PROVIDER_COMPAT) {
    error = "ai_api_key is empty";
  }
  if (error == NULL) {
    char* end;
    cfg->max_tokens = strtol(max_tokens, &end, 10);
    if (max_tokens[0] == '\0' || *end != '\0' || cfg->max_tokens < 1) {
      error = "ai_max_tokens must be a positive integer";
    }
  }
  if (error == NULL) {
    if (strcmp(approval, "required") == 0) {
      cfg->approval_required = 1;
    } else if (strcmp(approval, "none") == 0) {
      cfg->approval_required = 0;
    } else {
      error = "ai_tool_approval must be required or none";
    }
  }
  if (error == NULL) {
    const char* url_error = url_parse(endpoint, &cfg->endpoint);
    if (url_error != NULL) {
      error = fail("ai_endpoint: %s", url_error);
    }
  }
  if (error == NULL) {
    cfg->model = model;
    cfg->api_key = api_key;
    model = api_key = NULL;
  }
  free(text);
  free(provider);
  free(model);
  free(endpoint);
  free(api_key);
  free(max_tokens);
  free(approval);
  return error;
}
