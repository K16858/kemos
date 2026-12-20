#pragma once

#include <cstddef>
#include <cstdint>

#include "net/http.hpp"

constexpr int kTlsErrNoMemory = -20;
constexpr int kTlsErrHandshake = -21;
constexpr int kTlsErrCertificate = -22;
constexpr int kTlsErrNoEntropy = -23;

struct TlsStream;

// Task context only. TCP connect plus TLS 1.2 handshake with the same
// certificate validation as HttpRequestTls. Returns 0 and the stream, or a
// kTcpErr* / kTlsErr*; *message always points to a static description of a
// failure. A receive timeout is fatal for the stream.
int TlsOpen(const uint8_t ip[4], uint16_t port, const char* host,
            uint32_t timeout_ms, TlsStream** out, const char** message);
// Returns bytes read (> 0), 0 on close_notify, or a negative kTcpErr*.
int TlsRead(TlsStream* stream, uint8_t* buf, size_t max, uint32_t timeout_ms);
// Returns `len` or a negative kTcpErr*.
int TlsWrite(TlsStream* stream, const uint8_t* buf, size_t len);
// Sends close_notify, closes the TCP connection and frees the stream.
void TlsClose(TlsStream* stream);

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
