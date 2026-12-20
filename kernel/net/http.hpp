#pragma once

#include <cstddef>
#include <cstdint>

constexpr uint32_t kHttpRecvTimeoutMs = 10000;

// Byte stream under HTTP (TCP or TLS). send returns bytes sent (== len) or
// < 0; recv returns bytes read, 0 on close, < 0 on error/timeout.
// `default_port` is the scheme's port, left out of the Host header.
struct HttpTransport {
  int (*send)(void* ctx, const uint8_t* buf, size_t len);
  int (*recv)(void* ctx, uint8_t* buf, size_t max, uint32_t timeout_ms);
  void* ctx;
  uint16_t default_port;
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
// complete "Name: value\r\n" lines. Every receive waits up to
// `recv_timeout_ms`. Returns nullptr on success, otherwise a static error
// message.
const char* HttpRequest(const HttpTransport& transport, const char* method,
                        const char* host, uint16_t port, const char* path,
                        const char* headers, const uint8_t* body,
                        size_t body_len, uint32_t recv_timeout_ms,
                        HttpResponse& response);

// HttpRequest over a fresh TCP connection to `ip`.
const char* HttpRequestTcp(const uint8_t ip[4], const char* method,
                           const char* host, uint16_t port, const char* path,
                           const char* headers, const uint8_t* body,
                           size_t body_len, uint32_t recv_timeout_ms,
                           HttpResponse& response);
