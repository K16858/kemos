#pragma once

#include <cstddef>
#include <cstdint>

#include "net/http.hpp"

// Task context only. HttpRequest over TLS 1.2 (BearSSL) on a fresh TCP
// connection to `ip`. The server certificate is validated against the embedded
// trust anchors (trust_anchors.cpp) and `host`, which is also sent as SNI.
// Validity dates are checked against the wall clock (WallClockUnixSeconds), so
// they are only as good as the RTC or SNTP time. The handshake and every read
// use `recv_timeout_ms`. Returns nullptr on success, otherwise a static error
// message.
const char* HttpRequestTls(const uint8_t ip[4], const char* method,
                           const char* host, uint16_t port, const char* path,
                           const char* headers, const uint8_t* body,
                           size_t body_len, uint32_t recv_timeout_ms,
                           HttpResponse& response);
