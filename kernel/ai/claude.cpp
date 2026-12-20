#include "ai/claude.hpp"

#include <cstring>

#include "lib/config.hpp"
#include "lib/json.hpp"
#include "memory/heap.hpp"
#include "net/bytes.hpp"
#include "net/dns.hpp"
#include "net/http.hpp"
#include "net/tls.hpp"
#include "shell/printk.hpp"

namespace {

constexpr size_t kKeyMax = 256;
constexpr size_t kModelMax = 128;
constexpr size_t kEndpointMax = 128;
constexpr size_t kHeadersMax = 512;
constexpr size_t kBodyMax = 2304;
constexpr size_t kResponseMax = 24576;
constexpr size_t kArenaMax = 32768;
constexpr uint32_t kRecvTimeoutMs = 120000;
constexpr uint32_t kMaxTokensLimit = 8192;
constexpr char kPath[] = "/v1/messages";
constexpr char kApiHost[] = "api.anthropic.com";
constexpr uint16_t kApiPort = 443;

struct Session {
  char key[kKeyMax];
  char model[kModelMax];
  char endpoint[kEndpointMax];
  char headers[kHeadersMax];
  char body[kBodyMax];
  char response_headers[1024];
  uint8_t response[kResponseMax];
  uint8_t arena[kArenaMax];
};

void Wipe(volatile char* p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    p[i] = 0;
  }
}

bool Fail(ClaudeReply& reply, const char* format, const char* a = "",
          const char* b = "") {
  snprintk(reply.error, sizeof(reply.error), format, a, b);
  return false;
}

bool ReadKey(ClaudeReply& reply, const char* key, char* value, size_t cap,
             bool optional, bool* present) {
  const ConfigStatus status = ConfigGet(key, value, cap);
  if (status == ConfigStatus::kOk) {
    *present = true;
    return true;
  }
  *present = false;
  if (status == ConfigStatus::kMissing) {
    return optional ? true : Fail(reply, "%s is not set in /etc/kemos.conf", key);
  }
  if (status == ConfigStatus::kTooLong) {
    return Fail(reply, "%s is too long", key);
  }
  return Fail(reply, "%s", ConfigStatusMessage(status));
}

bool ParseUint(const char* s, uint32_t* out) {
  if (*s == '\0') {
    return false;
  }
  uint32_t v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9' || v > kMaxTokensLimit) {
      return false;
    }
    v = v * 10 + static_cast<uint32_t>(*s - '0');
  }
  *out = v;
  return true;
}

// endpoint is "http://host[:port]"; host is rewritten in place.
bool ParseEndpoint(char* endpoint, char** host, uint16_t* port) {
  static const char kScheme[] = "http://";
  if (strncmp(endpoint, kScheme, sizeof(kScheme) - 1) != 0) {
    return false;
  }
  char* h = endpoint + sizeof(kScheme) - 1;
  char* colon = strchr(h, ':');
  unsigned p = 80;
  if (colon != nullptr) {
    *colon = '\0';
    p = 0;
    const char* d = colon + 1;
    if (*d == '\0') {
      return false;
    }
    for (; *d != '\0'; ++d) {
      if (*d < '0' || *d > '9' || p > 65535) {
        return false;
      }
      p = p * 10 + static_cast<unsigned>(*d - '0');
    }
  }
  if (*h == '\0' || strchr(h, '/') != nullptr || p == 0 || p > 65535) {
    return false;
  }
  *host = h;
  *port = static_cast<uint16_t>(p);
  return true;
}

bool Append(char* buf, size_t cap, size_t* pos, const char* s) {
  const size_t n = strlen(s);
  if (n > cap - *pos) {
    return false;
  }
  memcpy(buf + *pos, s, n);
  *pos += n;
  return true;
}

bool BuildBody(Session& s, uint32_t max_tokens, const char* prompt) {
  char tokens[16];
  snprintk(tokens, sizeof(tokens), "%u", max_tokens);
  size_t pos = 0;
  return Append(s.body, kBodyMax, &pos, "{\"model\":") &&
         JsonQuote(s.model, s.body, kBodyMax, &pos) &&
         Append(s.body, kBodyMax, &pos, ",\"max_tokens\":") &&
         Append(s.body, kBodyMax, &pos, tokens) &&
         Append(s.body, kBodyMax, &pos,
                ",\"messages\":[{\"role\":\"user\",\"content\":") &&
         JsonQuote(prompt, s.body, kBodyMax, &pos) &&
         Append(s.body, kBodyMax, &pos, "}]}") && pos < kBodyMax &&
         (s.body[pos] = '\0', true);
}

void CopyString(const JsonValue* v, char* out, size_t cap) {
  const char* s = JsonString(v);
  if (s == nullptr) {
    out[0] = '\0';
    return;
  }
  const size_t n = strlen(s) < cap - 1 ? strlen(s) : cap - 1;
  memcpy(out, s, n);
  out[n] = '\0';
}

bool ParseReply(const JsonValue* doc, int status, ClaudeReply& reply) {
  const JsonValue* error = JsonGet(doc, "error");
  if (error != nullptr && error->type == JsonType::kObject) {
    char type[64];
    char message[192];
    CopyString(JsonGet(error, "type"), type, sizeof(type));
    CopyString(JsonGet(error, "message"), message, sizeof(message));
    reply.api_error = true;
    snprintk(reply.error, sizeof(reply.error), "API error (HTTP %d) %s: %s",
             status, type, message);
    return false;
  }
  if (status != 200) {
    snprintk(reply.error, sizeof(reply.error), "HTTP %d without error object",
             status);
    return false;
  }
  const JsonValue* content = JsonGet(doc, "content");
  if (content == nullptr || content->type != JsonType::kArray) {
    return Fail(reply, "response has no content array");
  }
  size_t used = 0;
  for (const JsonValue* block = content->first; block != nullptr;
       block = block->next) {
    const char* type = JsonString(JsonGet(block, "type"));
    if (type == nullptr || strcmp(type, "text") != 0) {
      continue;
    }
    const char* text = JsonString(JsonGet(block, "text"));
    if (text == nullptr) {
      return Fail(reply, "text block without text");
    }
    const size_t n = strlen(text);
    if (n >= sizeof(reply.text) - used) {
      return Fail(reply, "response text too long");
    }
    memcpy(reply.text + used, text, n);
    used += n;
    reply.text[used] = '\0';
  }
  CopyString(JsonGet(doc, "stop_reason"), reply.stop_reason,
             sizeof(reply.stop_reason));
  int64_t in = 0;
  int64_t out = 0;
  if (JsonInteger(JsonGet(doc, "usage.input_tokens"), &in) &&
      JsonInteger(JsonGet(doc, "usage.output_tokens"), &out) && in >= 0 &&
      out >= 0) {
    reply.has_usage = true;
    reply.input_tokens = static_cast<uint64_t>(in);
    reply.output_tokens = static_cast<uint64_t>(out);
  }
  return true;
}

bool Run(Session& s, const char* prompt, ClaudeReply& reply) {
  bool present;
  char tokens_text[16];
  uint32_t max_tokens;
  if (!ReadKey(reply, "ai_model", s.model, sizeof(s.model), false, &present) ||
      !ReadKey(reply, "ai_max_tokens", tokens_text, sizeof(tokens_text), false,
               &present)) {
    return false;
  }
  if (!ParseUint(tokens_text, &max_tokens) || max_tokens == 0) {
    return Fail(reply, "ai_max_tokens must be a number from 1 to 8192");
  }
  if (!ReadKey(reply, "ai_endpoint", s.endpoint, sizeof(s.endpoint), true,
               &present)) {
    return false;
  }
  const bool use_tls = !present;
  const char* host = kApiHost;
  uint16_t port = kApiPort;
  if (present) {
    char* endpoint_host;
    if (!ParseEndpoint(s.endpoint, &endpoint_host, &port)) {
      return Fail(reply, "ai_endpoint must be http://host[:port]");
    }
    host = endpoint_host;
  }
  if (!ReadKey(reply, "anthropic_api_key", s.key, sizeof(s.key), false,
               &present)) {
    return false;
  }
  if (!BuildBody(s, max_tokens, prompt)) {
    return Fail(reply, "request too large");
  }
  snprintk(s.headers, sizeof(s.headers),
           "x-api-key: %s\r\nanthropic-version: 2023-06-01\r\n"
           "content-type: application/json\r\n",
           s.key);

  uint8_t ip[4];
  if (!ParseIp(host, ip)) {
    DnsResult result;
    const char* err = DnsResolve(host, result);
    if (err != nullptr) {
      return Fail(reply, "%s", err);
    }
    NetCopy(ip, result.ip, 4);
  }
  HttpResponse resp = {};
  resp.headers = s.response_headers;
  resp.headers_cap = sizeof(s.response_headers);
  resp.body = s.response;
  resp.body_cap = kResponseMax;
  const auto request = use_tls ? HttpRequestTls : HttpRequestTcp;
  const char* err =
      request(ip, "POST", host, port, kPath, s.headers,
              reinterpret_cast<const uint8_t*>(s.body), strlen(s.body),
              kRecvTimeoutMs, resp);
  if (err != nullptr) {
    return Fail(reply, "request failed: %s", err);
  }
  if (resp.body_total > kResponseMax) {
    return Fail(reply, "response too large");
  }
  JsonArena arena = {s.arena, kArenaMax, 0};
  JsonError json_error;
  const JsonValue* doc =
      JsonParse(reinterpret_cast<const char*>(s.response), resp.body_total,
                arena, json_error);
  if (doc == nullptr) {
    snprintk(reply.error, sizeof(reply.error),
             "HTTP %d: invalid JSON in response (%s at offset %lu)",
             resp.status, json_error.message,
             static_cast<unsigned long long>(json_error.offset));
    return false;
  }
  return ParseReply(doc, resp.status, reply);
}

}  // namespace

bool ClaudeAsk(const char* prompt, ClaudeReply& reply) {
  reply = {};
  Session* s = static_cast<Session*>(KMalloc(sizeof(Session)));
  if (s == nullptr) {
    return Fail(reply, "out of memory");
  }
  s->key[0] = '\0';
  const bool ok = Run(*s, prompt, reply);
  Wipe(s->key, sizeof(s->key));
  Wipe(s->headers, sizeof(s->headers));
  KFree(s);
  return ok;
}
