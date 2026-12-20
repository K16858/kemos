#include "provider.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "json.h"
#include "tools.h"

const char kSystemPrompt[] =
    "You are an agent running on KEMOS, a small command-line operating system. "
    "Use the shell tool to run KEMOS shell commands (the help command lists them); "
    "results come back as JSON. Use read_file and write_file for files. Be concise.";

#define ERROR_TEXT_MAX 200

static char g_error[512];

static const char* fail(const char* format, ...) __attribute__((format(printf, 1, 2)));

static const char* fail(const char* format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(g_error, sizeof(g_error), format, args);
  va_end(args);
  return g_error;
}

static char* copy_n(const char* s, size_t n) {
  char* p = malloc(n + 1);
  if (p == NULL) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  memcpy(p, s, n);
  p[n] = '\0';
  return p;
}

static int g_call_serial;

// argsはJSONオブジェクトの文章(len==0なら空オブジェクト扱い)
static void add_call(Message* m, const char* id, const char* name, const char* args,
                     size_t args_len, const char* signature) {
  m->calls = realloc(m->calls, (size_t)(m->call_count + 1) * sizeof(ToolCall));
  if (m->calls == NULL) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  ToolCall* call = &m->calls[m->call_count++];
  memset(call, 0, sizeof(*call));
  if (id != NULL && id[0] != '\0') {
    call->id = strdup(id);
  } else {
    char text[24];
    snprintf(text, sizeof(text), "call_%d", ++g_call_serial);
    call->id = strdup(text);
  }
  call->name = strdup(name);
  call->signature = signature != NULL ? strdup(signature) : NULL;
  Json* parsed = NULL;
  if (args_len > 0 && json_parse(args, args_len, &parsed) == NULL &&
      parsed->type == JSON_OBJECT) {
    call->args = copy_n(args, args_len);
  } else {
    call->args = strdup("{}");
    call->bad_args = args_len > 0;
  }
  json_free(parsed);
}

static void add_text(Message* m, const char* text) {
  size_t old = m->text != NULL ? strlen(m->text) : 0;
  size_t n = strlen(text);
  m->text = realloc(m->text, old + n + 1);
  if (m->text == NULL) {
    fputs("agent: out of memory\n", stderr);
    exit(1);
  }
  memcpy(m->text + old, text, n + 1);
}

static const char* result_text(const Message* m) {
  return m->text != NULL && m->text[0] != '\0' ? m->text : "(no output)";
}

static void put_string(Buf* b, const char* s) { buf_json_string(b, s, strlen(s)); }

static void put_key(Buf* b, const char* key) {
  put_string(b, key);
  buf_putc(b, ':');
}

static void put_tools(Buf* b, int style) {
  for (int i = 0; i < kToolCount; ++i) {
    const ToolDef* t = &kTools[i];
    if (i > 0) {
      buf_putc(b, ',');
    }
    if (style == PROVIDER_CLAUDE) {
      buf_puts(b, "{\"name\":");
      put_string(b, t->name);
      buf_puts(b, ",\"description\":");
      put_string(b, t->description);
      buf_puts(b, ",\"input_schema\":");
    } else if (style == PROVIDER_GEMINI) {
      buf_puts(b, "{\"name\":");
      put_string(b, t->name);
      buf_puts(b, ",\"description\":");
      put_string(b, t->description);
      buf_puts(b, ",\"parameters\":");
    } else {
      buf_puts(b, "{\"type\":\"function\",\"function\":{\"name\":");
      put_string(b, t->name);
      buf_puts(b, ",\"description\":");
      put_string(b, t->description);
      buf_puts(b, ",\"parameters\":");
    }
    buf_puts(b, t->schema);
    buf_puts(b, style == PROVIDER_CLAUDE || style == PROVIDER_GEMINI ? "}" : "}}");
  }
}

static void build_claude(Buf* b, const Config* cfg, const Conversation* c) {
  buf_puts(b, "{\"model\":");
  put_string(b, cfg->model);
  buf_printf(b, ",\"max_tokens\":%ld,\"system\":", cfg->max_tokens);
  put_string(b, kSystemPrompt);
  buf_puts(b, ",\"tools\":[");
  put_tools(b, PROVIDER_CLAUDE);
  buf_puts(b, "],\"messages\":[");
  for (int i = 0; i < c->count; ++i) {
    const Message* m = &c->items[i];
    if (i > 0 && !(m->role == MSG_TOOL && c->items[i - 1].role == MSG_TOOL)) {
      buf_putc(b, ',');
    }
    if (m->role == MSG_USER) {
      buf_puts(b, "{\"role\":\"user\",\"content\":");
      put_string(b, m->text);
      buf_putc(b, '}');
    } else if (m->role == MSG_ASSISTANT) {
      buf_puts(b, "{\"role\":\"assistant\",\"content\":[");
      int first = 1;
      if (m->text != NULL && m->text[0] != '\0') {
        buf_puts(b, "{\"type\":\"text\",\"text\":");
        put_string(b, m->text);
        buf_putc(b, '}');
        first = 0;
      }
      for (int k = 0; k < m->call_count; ++k) {
        if (!first) {
          buf_putc(b, ',');
        }
        first = 0;
        buf_puts(b, "{\"type\":\"tool_use\",\"id\":");
        put_string(b, m->calls[k].id);
        buf_puts(b, ",\"name\":");
        put_string(b, m->calls[k].name);
        buf_puts(b, ",\"input\":");
        buf_puts(b, m->calls[k].args);
        buf_putc(b, '}');
      }
      buf_puts(b, "]}");
    } else {
      int starts = i == 0 || c->items[i - 1].role != MSG_TOOL;
      if (starts) {
        buf_puts(b, "{\"role\":\"user\",\"content\":[");
      } else {
        buf_putc(b, ',');
      }
      buf_puts(b, "{\"type\":\"tool_result\",\"tool_use_id\":");
      put_string(b, m->call_id);
      buf_puts(b, ",\"content\":");
      put_string(b, result_text(m));
      if (m->is_error) {
        buf_puts(b, ",\"is_error\":true");
      }
      buf_putc(b, '}');
      if (i + 1 == c->count || c->items[i + 1].role != MSG_TOOL) {
        buf_puts(b, "]}");
      }
    }
  }
  buf_puts(b, "]}");
}

static void build_openai(Buf* b, const Config* cfg, const Conversation* c) {
  buf_puts(b, "{\"model\":");
  put_string(b, cfg->model);
  buf_printf(b, ",\"%s\":%ld,\"tools\":[",
             cfg->provider == PROVIDER_OPENAI ? "max_completion_tokens" : "max_tokens",
             cfg->max_tokens);
  put_tools(b, PROVIDER_OPENAI);
  buf_puts(b, "],\"messages\":[{\"role\":\"system\",\"content\":");
  put_string(b, kSystemPrompt);
  buf_putc(b, '}');
  for (int i = 0; i < c->count; ++i) {
    const Message* m = &c->items[i];
    buf_putc(b, ',');
    if (m->role == MSG_USER) {
      buf_puts(b, "{\"role\":\"user\",\"content\":");
      put_string(b, m->text);
      buf_putc(b, '}');
    } else if (m->role == MSG_ASSISTANT) {
      buf_puts(b, "{\"role\":\"assistant\",\"content\":");
      put_string(b, m->text != NULL ? m->text : "");
      if (m->call_count > 0) {
        buf_puts(b, ",\"tool_calls\":[");
        for (int k = 0; k < m->call_count; ++k) {
          if (k > 0) {
            buf_putc(b, ',');
          }
          buf_puts(b, "{\"id\":");
          put_string(b, m->calls[k].id);
          buf_puts(b, ",\"type\":\"function\",\"function\":{\"name\":");
          put_string(b, m->calls[k].name);
          buf_puts(b, ",\"arguments\":");
          put_string(b, m->calls[k].args);
          buf_puts(b, "}}");
        }
        buf_putc(b, ']');
      }
      buf_putc(b, '}');
    } else {
      buf_puts(b, "{\"role\":\"tool\",\"tool_call_id\":");
      put_string(b, m->call_id);
      buf_puts(b, ",\"content\":");
      put_string(b, result_text(m));
      buf_putc(b, '}');
    }
  }
  buf_puts(b, "]}");
}

static void build_gemini(Buf* b, const Config* cfg, const Conversation* c) {
  buf_puts(b, "{\"systemInstruction\":{\"parts\":[{\"text\":");
  put_string(b, kSystemPrompt);
  buf_puts(b, "}]},\"tools\":[{\"functionDeclarations\":[");
  put_tools(b, PROVIDER_GEMINI);
  buf_printf(b, "]}],\"generationConfig\":{\"maxOutputTokens\":%ld},\"contents\":[",
             cfg->max_tokens);
  for (int i = 0; i < c->count; ++i) {
    const Message* m = &c->items[i];
    if (i > 0 && !(m->role == MSG_TOOL && c->items[i - 1].role == MSG_TOOL)) {
      buf_putc(b, ',');
    }
    if (m->role == MSG_USER) {
      buf_puts(b, "{\"role\":\"user\",\"parts\":[{\"text\":");
      put_string(b, m->text);
      buf_puts(b, "}]}");
    } else if (m->role == MSG_ASSISTANT) {
      buf_puts(b, "{\"role\":\"model\",\"parts\":[");
      int first = 1;
      if (m->text != NULL && m->text[0] != '\0') {
        buf_puts(b, "{\"text\":");
        put_string(b, m->text);
        buf_putc(b, '}');
        first = 0;
      }
      for (int k = 0; k < m->call_count; ++k) {
        if (!first) {
          buf_putc(b, ',');
        }
        first = 0;
        buf_puts(b, "{\"functionCall\":{\"name\":");
        put_string(b, m->calls[k].name);
        buf_puts(b, ",\"args\":");
        buf_puts(b, m->calls[k].args);
        buf_putc(b, '}');
        if (m->calls[k].signature != NULL) {
          buf_puts(b, ",\"thoughtSignature\":");
          put_string(b, m->calls[k].signature);
        }
        buf_putc(b, '}');
      }
      buf_puts(b, "]}");
    } else {
      int starts = i == 0 || c->items[i - 1].role != MSG_TOOL;
      if (starts) {
        buf_puts(b, "{\"role\":\"user\",\"parts\":[");
      } else {
        buf_putc(b, ',');
      }
      buf_puts(b, "{\"functionResponse\":{\"name\":");
      put_string(b, m->name);
      buf_puts(b, ",\"response\":{");
      put_key(b, m->is_error ? "error" : "result");
      put_string(b, result_text(m));
      buf_puts(b, "}}}");
      if (i + 1 == c->count || c->items[i + 1].role != MSG_TOOL) {
        buf_puts(b, "]}");
      }
    }
  }
  buf_puts(b, "]}");
}

static const char* parse_claude(const Json* root, Message* reply) {
  const Json* content = json_get(root, "content");
  if (content == NULL || content->type != JSON_ARRAY) {
    return "response has no content";
  }
  for (int i = 0; i < content->count; ++i) {
    const Json* block = json_at(content, i);
    const char* type = json_string(json_get(block, "type"), "");
    if (strcmp(type, "text") == 0) {
      add_text(reply, json_string(json_get(block, "text"), ""));
    } else if (strcmp(type, "tool_use") == 0) {
      const Json* input = json_get(block, "input");
      add_call(reply, json_string(json_get(block, "id"), ""),
               json_string(json_get(block, "name"), ""),
               input != NULL ? input->raw : NULL, input != NULL ? input->raw_len : 0, NULL);
    }
  }
  reply->truncated = strcmp(json_string(json_get(root, "stop_reason"), ""), "max_tokens") == 0;
  return NULL;
}

static const char* parse_openai(const Json* root, Message* reply) {
  const Json* choice = json_at(json_get(root, "choices"), 0);
  const Json* message = json_get(choice, "message");
  if (message == NULL) {
    return "response has no choices";
  }
  add_text(reply, json_string(json_get(message, "content"), ""));
  const Json* calls = json_get(message, "tool_calls");
  for (int i = 0; calls != NULL && i < calls->count; ++i) {
    const Json* call = json_at(calls, i);
    const Json* function = json_get(call, "function");
    const Json* args = json_get(function, "arguments");
    const char* text = NULL;
    size_t len = 0;
    if (args != NULL && args->type == JSON_STRING) {
      text = args->str;
      len = args->str_len;
    } else if (args != NULL && args->type == JSON_OBJECT) {
      text = args->raw;
      len = args->raw_len;
    }
    add_call(reply, json_string(json_get(call, "id"), ""),
             json_string(json_get(function, "name"), ""), text, len, NULL);
  }
  reply->truncated = strcmp(json_string(json_get(choice, "finish_reason"), ""), "length") == 0;
  return NULL;
}

static const char* parse_gemini(const Json* root, Message* reply) {
  const Json* candidate = json_at(json_get(root, "candidates"), 0);
  if (candidate == NULL) {
    const Json* feedback = json_get(root, "promptFeedback");
    return fail("response has no candidates (blocked: %s)",
                json_string(json_get(feedback, "blockReason"), "unknown"));
  }
  const Json* parts = json_get(json_get(candidate, "content"), "parts");
  for (int i = 0; parts != NULL && i < parts->count; ++i) {
    const Json* part = json_at(parts, i);
    const Json* call = json_get(part, "functionCall");
    const Json* thought = json_get(part, "thought");
    if (call != NULL) {
      const Json* args = json_get(call, "args");
      add_call(reply, NULL, json_string(json_get(call, "name"), ""),
               args != NULL ? args->raw : NULL, args != NULL ? args->raw_len : 0,
               json_string(json_get(part, "thoughtSignature"), NULL));
    } else if (thought == NULL || thought->type != JSON_BOOL || thought->raw[0] != 't') {
      add_text(reply, json_string(json_get(part, "text"), ""));
    }
  }
  reply->truncated = strcmp(json_string(json_get(candidate, "finishReason"), ""), "MAX_TOKENS") == 0;
  return NULL;
}

// 失敗応答から読める範囲の理由を作る
static const char* http_failure(const HttpResponse* res) {
  Json* root = NULL;
  const char* detail = NULL;
  char fallback[ERROR_TEXT_MAX + 1];
  if (json_parse(res->body, res->body_len, &root) == NULL) {
    const Json* error = json_get(root, "error");
    const char* type = json_string(json_get(error, "type"), json_string(json_get(error, "status"), NULL));
    const char* message = json_string(json_get(error, "message"), json_string(error, NULL));
    if (message != NULL) {
      detail = type != NULL ? fail("HTTP %d: %s: %s", res->status, type, message)
                            : fail("HTTP %d: %s", res->status, message);
    }
  }
  if (detail == NULL) {
    size_t n = res->body_len < ERROR_TEXT_MAX ? res->body_len : ERROR_TEXT_MAX;
    memcpy(fallback, res->body, n);
    fallback[n] = '\0';
    detail = fail("HTTP %d: %s", res->status, fallback);
  }
  json_free(root);
  return detail;
}

const char* provider_chat(const Config* cfg, const Conversation* conversation, Message* reply) {
  Buf body = {0};
  Buf path = {0};
  Buf auth = {0};
  const char* headers[3] = {NULL, NULL, NULL};
  switch (cfg->provider) {
    case PROVIDER_CLAUDE:
      build_claude(&body, cfg, conversation);
      buf_puts(&path, "/v1/messages");
      buf_puts(&auth, "x-api-key: ");
      buf_puts(&auth, cfg->api_key);
      headers[0] = auth.data;
      headers[1] = "anthropic-version: 2023-06-01";
      break;
    case PROVIDER_OPENAI:
    case PROVIDER_COMPAT:
      build_openai(&body, cfg, conversation);
      buf_puts(&path, "/v1/chat/completions");
      if (cfg->api_key[0] != '\0') {
        buf_puts(&auth, "Authorization: Bearer ");
        buf_puts(&auth, cfg->api_key);
        headers[0] = auth.data;
      }
      break;
    case PROVIDER_GEMINI:
      build_gemini(&body, cfg, conversation);
      buf_puts(&path, "/v1beta/models/");
      buf_puts(&path, cfg->model);
      buf_puts(&path, ":generateContent");
      buf_puts(&auth, "x-goog-api-key: ");
      buf_puts(&auth, cfg->api_key);
      headers[0] = auth.data;
      break;
  }
  HttpResponse res = {0};
  const char* error = http_post(&cfg->endpoint, path.data, headers, body.data, body.len, &res);
  buf_free(&body);
  buf_free(&path);
  buf_free(&auth);
  if (error != NULL) {
    return error;
  }
  if (res.status != 200) {
    error = http_failure(&res);
    free(res.body);
    return error;
  }
  Json* root = NULL;
  const char* parse_error = json_parse(res.body, res.body_len, &root);
  if (parse_error != NULL) {
    free(res.body);
    return fail("response is not valid JSON: %s", parse_error);
  }
  memset(reply, 0, sizeof(*reply));
  reply->role = MSG_ASSISTANT;
  switch (cfg->provider) {
    case PROVIDER_CLAUDE:
      error = parse_claude(root, reply);
      break;
    case PROVIDER_OPENAI:
    case PROVIDER_COMPAT:
      error = parse_openai(root, reply);
      break;
    case PROVIDER_GEMINI:
      error = parse_gemini(root, reply);
      break;
  }
  json_free(root);
  free(res.body);
  if (error != NULL) {
    message_free(reply);
  }
  return error;
}
