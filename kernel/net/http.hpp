#pragma once

#include <cstddef>
#include <cstdint>

// Byte stream under HTTP; TCP now, TLS later. send returns bytes sent
// (== len) or < 0; recv returns bytes read, 0 on close, < 0 on error/timeout.
struct HttpTransport {
  int (*send)(void* ctx, const uint8_t* buf, size_t len);
  int (*recv)(void* ctx, uint8_t* buf, size_t max, uint32_t timeout_ms);
  void* ctx;
};

struct HttpResponse {
  int status;
  // Caller-provided buffers; headers get one "Name: value" per line, each
  // ending in LF (NUL-terminated, without the status line); body gets the
  // first `body_cap` body bytes.
  char* headers;
  size_t headers_cap;
  uint8_t* body;
  size_t body_cap;
  // Optional: called with every decoded body piece, even beyond body_cap.
  void (*on_body)(void* ctx, const uint8_t* data, size_t len);
  void* on_body_ctx;
  size_t body_total;
};

// Task context only. Sends one request with `Connection: close` and reads the
// response (Content-Length, chunked, or until close). `headers` is zero or more
// complete "Name: value\r\n" lines. Returns nullptr on success, otherwise a
// static error message.
const char* HttpRequest(const HttpTransport& transport, const char* method,
                        const char* host, uint16_t port, const char* path,
                        const char* headers, const uint8_t* body,
                        size_t body_len, HttpResponse& response);

// HttpRequest over a fresh TCP connection to `ip`.
const char* HttpRequestTcp(const uint8_t ip[4], const char* method,
                           const char* host, uint16_t port, const char* path,
                           const char* headers, const uint8_t* body,
                           size_t body_len, HttpResponse& response);
