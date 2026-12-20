#include "net/tls.hpp"

#include "crypto/random.hpp"
#include "drivers/rtc.hpp"
#include "memory/heap.hpp"
#include "net/tcp.hpp"
#include "net/trust_anchors.hpp"

struct TlsStream {
  br_ssl_client_context client;
  br_x509_minimal_context x509;
  br_sslio_context io;
  unsigned char buffer[BR_SSL_BUFSIZE_BIDI];
  int tcp;
  uint32_t timeout_ms;
  bool peer_closed;
  bool timed_out;
};

namespace {

constexpr uint32_t kConnectTimeoutMs = 5000;
constexpr uint32_t kSecondsPerDay = 86400;
constexpr uint32_t kDaysToUnixEpoch = 719528;
constexpr size_t kSeedBytes = 32;

void InitProfile(TlsStream& c) {
  static const uint16_t kSuites[] = {
      BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
      BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
      BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
      BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
      BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
      BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
  };
  struct Hash {
    int id;
    const br_hash_class* vtable;
  };
  static const Hash kHashes[] = {
      {br_sha256_ID, &br_sha256_vtable},
      {br_sha384_ID, &br_sha384_vtable},
      {br_sha512_ID, &br_sha512_vtable},
  };
  br_ssl_client_context* cc = &c.client;
  br_x509_minimal_context* xc = &c.x509;
  br_ssl_client_zero(cc);
  br_ssl_engine_set_versions(&cc->eng, BR_TLS12, BR_TLS12);
  br_x509_minimal_init(xc, &br_sha256_vtable, kTrustAnchors, kTrustAnchorCount);
  br_ssl_engine_set_suites(&cc->eng, kSuites,
                           sizeof(kSuites) / sizeof(kSuites[0]));
  br_ssl_client_set_default_rsapub(cc);
  br_ssl_engine_set_default_rsavrfy(&cc->eng);
  br_ssl_engine_set_default_ecdsa(&cc->eng);
  br_x509_minimal_set_rsa(xc, br_ssl_engine_get_rsavrfy(&cc->eng));
  br_x509_minimal_set_ecdsa(xc, br_ssl_engine_get_ec(&cc->eng),
                            br_ssl_engine_get_ecdsa(&cc->eng));
  for (const Hash& h : kHashes) {
    br_ssl_engine_set_hash(&cc->eng, h.id, h.vtable);
    br_x509_minimal_set_hash(xc, h.id, h.vtable);
  }
  br_ssl_engine_set_x509(&cc->eng, &xc->vtable);
  br_ssl_engine_set_prf_sha256(&cc->eng, &br_tls12_sha256_prf);
  br_ssl_engine_set_prf_sha384(&cc->eng, &br_tls12_sha384_prf);
  br_ssl_engine_set_default_aes_gcm(&cc->eng);
  br_ssl_engine_set_default_chapol(&cc->eng);
  br_ssl_engine_set_buffer(&cc->eng, c.buffer, sizeof(c.buffer), 1);
}

int LowRead(void* ctx, unsigned char* buf, size_t len) {
  TlsStream& c = *static_cast<TlsStream*>(ctx);
  const int n = TcpRecv(c.tcp, buf, len, c.timeout_ms);
  if (n > 0) {
    return n;
  }
  c.peer_closed = n == 0;
  c.timed_out = n == kTcpErrTimeout;
  return -1;
}

int LowWrite(void* ctx, const unsigned char* buf, size_t len) {
  const int n = TcpSend(static_cast<TlsStream*>(ctx)->tcp, buf, len);
  return n > 0 ? n : -1;
}

const char* ErrorMessage(const TlsStream& c) {
  const int error = br_ssl_engine_last_error(&c.client.eng);
  if (error >= BR_ERR_RECV_FATAL_ALERT && error < BR_ERR_SEND_FATAL_ALERT) {
    return "TLS: server sent a fatal alert";
  }
  if (error >= BR_ERR_SEND_FATAL_ALERT) {
    return "TLS: handshake failed, alert sent to server";
  }
  switch (error) {
    case BR_ERR_OK:
      return "TLS: connection closed";
    case BR_ERR_IO:
      if (c.timed_out) {
        return "TLS: receive timed out";
      }
      return c.peer_closed ? "TLS: connection closed without close_notify"
                           : "TLS: transport error";
    case BR_ERR_NO_RANDOM:
      return "TLS: random generator not seeded";
    case BR_ERR_BAD_MAC:
      return "TLS: record authentication failed";
    case BR_ERR_BAD_SIGNATURE:
      return "TLS: bad server key exchange signature";
    case BR_ERR_UNSUPPORTED_VERSION:
    case BR_ERR_BAD_VERSION:
      return "TLS: server does not support TLS 1.2";
    case BR_ERR_BAD_CIPHER_SUITE:
      return "TLS: no common cipher suite";
    case BR_ERR_X509_EXPIRED:
      return "certificate expired or not yet valid";
    case BR_ERR_X509_TIME_UNKNOWN:
      return "certificate validation needs the time";
    case BR_ERR_X509_NOT_TRUSTED:
      return "unknown CA: certificate chain is not trusted";
    case BR_ERR_X509_BAD_SERVER_NAME:
      return "bad hostname: certificate is for another name";
    case BR_ERR_X509_DN_MISMATCH:
      return "certificate chain issuer mismatch";
    case BR_ERR_X509_BAD_SIGNATURE:
      return "certificate signature is invalid";
    case BR_ERR_X509_WEAK_PUBLIC_KEY:
      return "certificate public key is too weak";
    case BR_ERR_X509_NOT_CA:
    case BR_ERR_X509_FORBIDDEN_KEY_USAGE:
      return "certificate chain is not allowed to sign";
    case BR_ERR_X509_EMPTY_CHAIN:
      return "server sent no certificate";
    default:
      return error >= BR_ERR_X509_OK ? "certificate is malformed or unsupported"
                                     : "TLS: protocol error";
  }
}

int TlsSend(void* ctx, const uint8_t* buf, size_t len) {
  TlsStream& c = *static_cast<TlsStream*>(ctx);
  if (br_sslio_write_all(&c.io, buf, len) < 0 || br_sslio_flush(&c.io) < 0) {
    return -1;
  }
  return static_cast<int>(len);
}

int TlsRecv(void* ctx, uint8_t* buf, size_t max, uint32_t timeout_ms) {
  TlsStream& c = *static_cast<TlsStream*>(ctx);
  c.timeout_ms = timeout_ms;
  const int n = br_sslio_read(&c.io, buf, max);
  if (n >= 0) {
    return n;
  }
  return br_ssl_engine_last_error(&c.client.eng) == BR_ERR_OK ? 0 : -1;
}

}  // namespace

int TlsOpen(const uint8_t ip[4], uint16_t port, const char* host,
            uint32_t timeout_ms, TlsStream** out, const char** message) {
  uint8_t seed[kSeedBytes];
  if (!RandomBytes(seed, sizeof(seed))) {
    *message = "TLS: random generator not seeded";
    return kTlsErrNoEntropy;
  }
  TlsStream* c = static_cast<TlsStream*>(KMalloc(sizeof(TlsStream)));
  if (c == nullptr) {
    *message = "out of memory";
    return kTlsErrNoMemory;
  }
  c->tcp = TcpConnect(ip, port, kConnectTimeoutMs);
  if (c->tcp < 0) {
    const int tcp_error = c->tcp;
    KFree(c);
    *message = TcpErrorName(tcp_error);
    return tcp_error;
  }
  c->timeout_ms = timeout_ms;
  c->peer_closed = false;
  c->timed_out = false;
  InitProfile(*c);
  br_ssl_engine_inject_entropy(&c->client.eng, seed, sizeof(seed));
  const uint64_t now = WallClockUnixSeconds();
  br_x509_minimal_set_time(
      &c->x509, static_cast<uint32_t>(now / kSecondsPerDay) + kDaysToUnixEpoch,
      static_cast<uint32_t>(now % kSecondsPerDay));
  br_sslio_init(&c->io, &c->client.eng, LowRead, c, LowWrite, c);
  if (!br_ssl_client_reset(&c->client, host, 0) || br_sslio_flush(&c->io) < 0) {
    *message = ErrorMessage(*c);
    const int error = br_ssl_engine_last_error(&c->client.eng);
    const bool timed_out = c->timed_out;
    TlsClose(c);
    if (timed_out) {
      return kTcpErrTimeout;
    }
    return error >= BR_ERR_X509_OK && error < BR_ERR_RECV_FATAL_ALERT
               ? kTlsErrCertificate
               : kTlsErrHandshake;
  }
  *out = c;
  return 0;
}

int TlsRead(TlsStream* c, uint8_t* buf, size_t max, uint32_t timeout_ms) {
  const int n = TlsRecv(c, buf, max, timeout_ms);
  if (n >= 0) {
    return n;
  }
  return c->timed_out ? kTcpErrTimeout : kTcpErrClosed;
}

int TlsWrite(TlsStream* c, const uint8_t* buf, size_t len) {
  return TlsSend(c, buf, len) < 0 ? kTcpErrClosed : static_cast<int>(len);
}

void TlsClose(TlsStream* c) {
  if (br_ssl_engine_last_error(&c->client.eng) == BR_ERR_OK) {
    br_ssl_engine_close(&c->client.eng);
    br_sslio_flush(&c->io);
  }
  TcpClose(c->tcp);
  KFree(c);
}

const char* HttpRequestTls(const uint8_t ip[4], const char* method,
                           const char* host, uint16_t port, const char* path,
                           const char* headers, const uint8_t* body,
                           size_t body_len, uint32_t recv_timeout_ms,
                           HttpResponse& response) {
  TlsStream* c;
  const char* error;
  if (TlsOpen(ip, port, host, recv_timeout_ms, &c, &error) != 0) {
    return error;
  }
  const HttpTransport transport = {TlsSend, TlsRecv, c, 443};
  error = HttpRequest(transport, method, host, port, path, headers, body,
                      body_len, recv_timeout_ms, response);
  if (error != nullptr && br_ssl_engine_last_error(&c->client.eng) != 0) {
    error = ErrorMessage(*c);
  }
  TlsClose(c);
  return error;
}
