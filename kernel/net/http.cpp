#include "net/http.hpp"

#include "net/tcp.hpp"

namespace {

constexpr uint32_t kConnectTimeoutMs = 5000;
constexpr size_t kLineMax = 256;

struct Reader {
  const HttpTransport* transport;
  uint32_t timeout_ms;
  uint8_t buf[1460];
  size_t pos;
  size_t len;
  const char* error;
};

bool Fill(Reader& r) {
  const int n = r.transport->recv(r.transport->ctx, r.buf, sizeof(r.buf),
                                  r.timeout_ms);
  if (n < 0) {
    r.error = "receive failed";
    return false;
  }
  if (n == 0) {
    return false;
  }
  r.pos = 0;
  r.len = static_cast<size_t>(n);
  return true;
}

bool ReadByte(Reader& r, uint8_t& b) {
  if (r.pos == r.len && !Fill(r)) {
    return false;
  }
  b = r.buf[r.pos++];
  return true;
}

// Reads a CRLF-terminated line into `line` (without CRLF, truncated at cap).
bool ReadLine(Reader& r, char* line, size_t cap, size_t& len) {
  len = 0;
  for (;;) {
    uint8_t b;
    if (!ReadByte(r, b)) {
      return false;
    }
    if (b == '\n') {
      if (len > 0 && line[len - 1] == '\r') {
        --len;
      }
      line[len] = '\0';
      return true;
    }
    if (len + 1 < cap) {
      line[len++] = static_cast<char>(b);
    }
  }
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

// Returns the value of header `name` (lowercase, with colon) or nullptr.
const char* FindHeader(const char* headers, const char* name) {
  for (const char* line = headers; *line != '\0';) {
    const char* n = name;
    const char* c = line;
    while (*n != '\0' && Lower(*c) == *n) {
      ++n;
      ++c;
    }
    if (*n == '\0') {
      while (*c == ' ') {
        ++c;
      }
      return c;
    }
    while (*line != '\0' && *line != '\n') {
      ++line;
    }
    if (*line == '\n') {
      ++line;
    }
  }
  return nullptr;
}

bool ParseNumber(const char* s, unsigned base, size_t& value) {
  value = 0;
  bool any = false;
  for (;; ++s) {
    unsigned d;
    if (*s >= '0' && *s <= '9') {
      d = static_cast<unsigned>(*s - '0');
    } else if (base == 16 && Lower(*s) >= 'a' && Lower(*s) <= 'f') {
      d = static_cast<unsigned>(Lower(*s) - 'a') + 10;
    } else {
      return any;
    }
    value = value * base + d;
    any = true;
  }
}

void Deliver(HttpResponse& resp, const uint8_t* data, size_t len) {
  if (resp.body_total < resp.body_cap) {
    size_t n = resp.body_cap - resp.body_total;
    n = n < len ? n : len;
    for (size_t i = 0; i < n; ++i) {
      resp.body[resp.body_total + i] = data[i];
    }
  }
  if (resp.on_body != nullptr) {
    resp.on_body(resp.on_body_ctx, data, len);
  }
  resp.body_total += len;
}

// Copies `len` body bytes from the stream; false when the stream ends early.
bool ReadBody(Reader& r, HttpResponse& resp, size_t len) {
  while (len > 0) {
    if (r.pos == r.len && !Fill(r)) {
      return false;
    }
    size_t n = r.len - r.pos;
    n = n < len ? n : len;
    Deliver(resp, r.buf + r.pos, n);
    r.pos += n;
    len -= n;
  }
  return true;
}

bool ReadChunked(Reader& r, HttpResponse& resp) {
  char line[kLineMax];
  size_t len;
  for (;;) {
    size_t size;
    if (!ReadLine(r, line, sizeof(line), len) || !ParseNumber(line, 16, size)) {
      return false;
    }
    if (size == 0) {
      do {
        if (!ReadLine(r, line, sizeof(line), len)) {
          return false;
        }
      } while (len > 0);
      return true;
    }
    if (!ReadBody(r, resp, size) || !ReadLine(r, line, sizeof(line), len)) {
      return false;
    }
  }
}

bool SendAll(const HttpTransport& t, const char* s) {
  size_t len = 0;
  while (s[len] != '\0') {
    ++len;
  }
  return len == 0 ||
         t.send(t.ctx, reinterpret_cast<const uint8_t*>(s), len) ==
             static_cast<int>(len);
}

size_t AppendUint(char* out, size_t value) {
  char digits[20];
  size_t n = 0;
  do {
    digits[n++] = static_cast<char>('0' + value % 10);
    value /= 10;
  } while (value > 0);
  for (size_t i = 0; i < n; ++i) {
    out[i] = digits[n - 1 - i];
  }
  return n;
}

bool Equals(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

}  // namespace

const char* HttpRequest(const HttpTransport& t, const char* method,
                        const char* host, uint16_t port, const char* path,
                        const char* headers, const uint8_t* body,
                        size_t body_len, uint32_t recv_timeout_ms,
                        HttpResponse& resp) {
  resp.status = 0;
  resp.body_total = 0;
  resp.headers[0] = '\0';
  char tail[48];
  size_t n = 0;
  if (body_len > 0) {
    const char kLength[] = "Content-Length: ";
    for (; kLength[n] != '\0'; ++n) {
      tail[n] = kLength[n];
    }
    n += AppendUint(tail + n, body_len);
    tail[n++] = '\r';
    tail[n++] = '\n';
  }
  tail[n++] = '\r';
  tail[n++] = '\n';
  tail[n] = '\0';

  char port_text[8] = "";
  if (port != t.default_port) {
    port_text[0] = ':';
    port_text[1 + AppendUint(port_text + 1, port)] = '\0';
  }
  const bool sent =
      SendAll(t, method) && SendAll(t, " ") && SendAll(t, path) &&
      SendAll(t, " HTTP/1.1\r\nHost: ") && SendAll(t, host) &&
      SendAll(t, port_text) && SendAll(t, "\r\nConnection: close\r\n") &&
      SendAll(t, headers) && SendAll(t, tail) &&
      (body_len == 0 ||
       t.send(t.ctx, body, body_len) == static_cast<int>(body_len));
  if (!sent) {
    return "send failed";
  }

  Reader r;
  r.transport = &t;
  r.timeout_ms = recv_timeout_ms;
  r.pos = r.len = 0;
  r.error = "connection closed before response";
  char line[kLineMax];
  size_t len;
  if (!ReadLine(r, line, sizeof(line), len)) {
    return r.error;
  }
  size_t status;
  const char* p = line;
  while (*p != '\0' && *p != ' ') {
    ++p;
  }
  while (*p == ' ') {
    ++p;
  }
  if (line[0] != 'H' || !ParseNumber(p, 10, status)) {
    return "bad status line";
  }
  resp.status = static_cast<int>(status);

  size_t used = 0;
  for (;;) {
    r.error = "truncated headers";
    if (!ReadLine(r, line, sizeof(line), len)) {
      return r.error;
    }
    if (len == 0) {
      break;
    }
    if (used + len + 2 >= resp.headers_cap) {
      return "headers too large";
    }
    for (size_t i = 0; i < len; ++i) {
      resp.headers[used++] = line[i];
    }
    resp.headers[used++] = '\n';
    resp.headers[used] = '\0';
  }

  if (Equals(method, "HEAD") || status < 200 || status == 204 ||
      status == 304) {
    return nullptr;
  }
  const char* encoding = FindHeader(resp.headers, "transfer-encoding:");
  const char* length = FindHeader(resp.headers, "content-length:");
  r.error = nullptr;
  if (encoding != nullptr && Lower(encoding[0]) == 'c') {
    return ReadChunked(r, resp) ? nullptr
                                : (r.error != nullptr ? r.error
                                                      : "truncated body");
  }
  if (length != nullptr) {
    size_t total;
    if (!ParseNumber(length, 10, total)) {
      return "bad content-length";
    }
    return ReadBody(r, resp, total)
               ? nullptr
               : (r.error != nullptr ? r.error : "truncated body");
  }
  while (ReadBody(r, resp, sizeof(r.buf))) {
  }
  return r.error;
}

namespace {

int TcpSendCb(void* ctx, const uint8_t* buf, size_t len) {
  return TcpSend(*static_cast<int*>(ctx), buf, len);
}

int TcpRecvCb(void* ctx, uint8_t* buf, size_t max, uint32_t timeout_ms) {
  return TcpRecv(*static_cast<int*>(ctx), buf, max, timeout_ms);
}

}  // namespace

const char* HttpRequestTcp(const uint8_t ip[4], const char* method,
                           const char* host, uint16_t port, const char* path,
                           const char* headers, const uint8_t* body,
                           size_t body_len, uint32_t recv_timeout_ms,
                           HttpResponse& response) {
  int handle = TcpConnect(ip, port, kConnectTimeoutMs);
  if (handle < 0) {
    return TcpErrorName(handle);
  }
  const HttpTransport transport = {TcpSendCb, TcpRecvCb, &handle, 80};
  const char* error = HttpRequest(transport, method, host, port, path, headers,
                                  body, body_len, recv_timeout_ms, response);
  TcpClose(handle);
  return error;
}
