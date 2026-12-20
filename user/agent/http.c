#include "http.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "json.h"
#include "ulib.h"

// 非ストリーミング応答は生成が終わるまで1バイトも届かない。TLSの受信タイムアウトは
// 接続を壊すので、長く待てるようにしておく
#define TIMEOUT_MS 300000ul
#define HEADER_MAX 16384

static char g_error[160];

static const char* fail(const char* what, long err) {
  snprintf(g_error, sizeof(g_error), "%s: %s", what, strerror((int)err));
  return g_error;
}

static int starts_with(const char* s, const char* prefix) {
  return strncmp(s, prefix, strlen(prefix)) == 0;
}

const char* url_parse(const char* text, Url* url) {
  const char* p = text;
  if (starts_with(p, "https://")) {
    url->tls = 1;
    p += 8;
  } else if (starts_with(p, "http://")) {
    url->tls = 0;
    p += 7;
  } else {
    return "endpoint must start with http:// or https://";
  }
  size_t host_len = strcspn(p, ":/");
  if (host_len == 0 || host_len >= sizeof(url->host)) {
    return "bad host in endpoint";
  }
  memcpy(url->host, p, host_len);
  url->host[host_len] = '\0';
  p += host_len;
  url->port = url->tls ? 443 : 80;
  if (*p == ':') {
    unsigned long port = 0;
    ++p;
    if (*p < '0' || *p > '9') {
      return "bad port in endpoint";
    }
    for (; *p >= '0' && *p <= '9'; ++p) {
      port = port * 10 + (unsigned long)(*p - '0');
      if (port > 65535) {
        return "bad port in endpoint";
      }
    }
    if (port == 0) {
      return "bad port in endpoint";
    }
    url->port = (unsigned)port;
  }
  size_t prefix_len = strlen(p);
  while (prefix_len > 0 && p[prefix_len - 1] == '/') {
    --prefix_len;
  }
  if (prefix_len >= sizeof(url->prefix)) {
    return "endpoint path too long";
  }
  memcpy(url->prefix, p, prefix_len);
  url->prefix[prefix_len] = '\0';
  return NULL;
}

static int parse_ip(const char* s, unsigned long* ip) {
  unsigned long value = 0;
  for (int part = 0; part < 4; ++part) {
    if (*s < '0' || *s > '9') {
      return 0;
    }
    unsigned long octet = 0;
    while (*s >= '0' && *s <= '9') {
      octet = octet * 10 + (unsigned long)(*s++ - '0');
      if (octet > 255) {
        return 0;
      }
    }
    value = (value << 8) | octet;
    if (part < 3 && *s++ != '.') {
      return 0;
    }
  }
  *ip = value;
  return *s == '\0';
}

static const char* find_header_end(const char* data, size_t len, size_t* body_start) {
  for (size_t i = 0; i + 3 < len; ++i) {
    if (memcmp(data + i, "\r\n\r\n", 4) == 0) {
      *body_start = i + 4;
      return data + i;
    }
  }
  return NULL;
}

typedef struct {
  int status;
  long content_length;
  int chunked;
} Head;

static const char* parse_head(const char* head, size_t len, Head* h) {
  if (len < 12 || !starts_with(head, "HTTP/1.") || head[8] != ' ') {
    return "bad HTTP status line";
  }
  h->status = atoi(head + 9);
  h->content_length = -1;
  h->chunked = 0;
  const char* end = head + len;
  const char* next = memchr(head, '\n', len);
  while (next != NULL && next + 1 < end) {
    const char* line = next + 1;
    next = memchr(line, '\n', (size_t)(end - line));
    const char* eol = next != NULL ? next : end;
    if (strncasecmp(line, "content-length:", 15) == 0) {
      h->content_length = strtol(line + 15, NULL, 10);
    } else if (strncasecmp(line, "transfer-encoding:", 18) == 0) {
      size_t n = (size_t)(eol - (line + 18));
      for (size_t i = 0; i + 7 <= n; ++i) {
        if (strncasecmp(line + 18 + i, "chunked", 7) == 0) {
          h->chunked = 1;
        }
      }
    }
  }
  return NULL;
}

// 1: 完結 0: 続きが必要 -1: 不正。完結したらoutへ本体を詰める
static int decode_chunked(const char* in, size_t n, Buf* out) {
  size_t pos = 0;
  for (;;) {
    const char* eol = memchr(in + pos, '\n', n - pos);
    if (eol == NULL) {
      return 0;
    }
    char* end;
    unsigned long size = strtoul(in + pos, &end, 16);
    if (end == in + pos) {
      return -1;
    }
    pos = (size_t)(eol - in) + 1;
    if (size == 0) {
      for (;;) {
        eol = memchr(in + pos, '\n', n - pos);
        if (eol == NULL) {
          return 0;
        }
        int blank = eol == in + pos || (eol == in + pos + 1 && in[pos] == '\r');
        pos = (size_t)(eol - in) + 1;
        if (blank) {
          return 1;
        }
      }
    }
    if (n - pos < size + 2) {
      return 0;
    }
    buf_append(out, in + pos, size);
    pos += size + 2;
  }
}

static void request_text(const Url* base, const char* path, const char* const* headers,
                         size_t body_len, Buf* out) {
  buf_puts(out, "POST ");
  buf_puts(out, base->prefix);
  buf_puts(out, path);
  buf_puts(out, " HTTP/1.1\r\nHost: ");
  buf_puts(out, base->host);
  if (base->port != (base->tls ? 443u : 80u)) {
    buf_printf(out, ":%u", base->port);
  }
  buf_puts(out, "\r\nConnection: close\r\nAccept-Encoding: identity\r\n"
                "Content-Type: application/json\r\nContent-Length: ");
  buf_printf(out, "%lu\r\n", (unsigned long)body_len);
  for (; *headers != NULL; ++headers) {
    buf_puts(out, *headers);
    buf_puts(out, "\r\n");
  }
  buf_puts(out, "\r\n");
}

const char* http_post(const Url* base, const char* path, const char* const* headers,
                      const char* body, size_t body_len, HttpResponse* out) {
  unsigned long ip;
  if (!parse_ip(base->host, &ip)) {
    long resolved = dns_resolve(base->host);
    if (resolved < 0) {
      return fail("resolve", -resolved);
    }
    ip = (unsigned long)resolved;
  }
  long fd = base->tls ? tls_connect(ip, base->port, base->host, TIMEOUT_MS)
                      : tcp_connect(ip, base->port, TIMEOUT_MS);
  if (fd < 0) {
    return fail("connect", -fd);
  }

  Buf request = {0};
  request_text(base, path, headers, body_len, &request);
  buf_append(&request, body, body_len);
  long sent = write((int)fd, request.data, request.len);
  buf_free(&request);
  if (sent < 0) {
    close((int)fd);
    return fail("send", errno);
  }

  Buf raw = {0};
  const char* error = NULL;
  Head head = {0};
  size_t body_start = 0;
  int have_head = 0;
  Buf decoded = {0};
  for (;;) {
    char chunk[1024];
    long n = read((int)fd, chunk, sizeof(chunk));
    if (n < 0) {
      error = fail("receive", errno);
      break;
    }
    if (n == 0) {
      if (!have_head || (head.chunked || head.content_length >= 0)) {
        error = "connection closed before the response was complete";
      }
      break;
    }
    buf_append(&raw, chunk, (size_t)n);
    if (!have_head) {
      if (find_header_end(raw.data, raw.len, &body_start) == NULL) {
        if (raw.len > HEADER_MAX) {
          error = "response header too long";
          break;
        }
        continue;
      }
      error = parse_head(raw.data, body_start, &head);
      if (error != NULL) {
        break;
      }
      have_head = 1;
    }
    if (head.chunked) {
      decoded.len = 0;
      int rc = decode_chunked(raw.data + body_start, raw.len - body_start, &decoded);
      if (rc < 0) {
        error = "bad chunked encoding";
        break;
      }
      if (rc == 1) {
        break;
      }
    } else if (head.content_length >= 0 &&
               raw.len - body_start >= (size_t)head.content_length) {
      break;
    }
  }
  close((int)fd);
  if (error == NULL) {
    out->status = head.status;
    if (head.chunked) {
      out->body_len = decoded.len;
      out->body = buf_take(&decoded);
    } else {
      out->body_len = head.content_length >= 0 ? (size_t)head.content_length
                                               : raw.len - body_start;
      out->body = malloc(out->body_len + 1);
      if (out->body == NULL) {
        error = "out of memory";
      } else {
        memcpy(out->body, raw.data + body_start, out->body_len);
        out->body[out->body_len] = '\0';
      }
    }
  }
  buf_free(&raw);
  buf_free(&decoded);
  return error;
}
