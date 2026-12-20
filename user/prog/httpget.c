#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"

#define TIMEOUT_MS 10000
#define HOST_MAX 128
#define PATH_MAX 512
#define HEADER_MAX 4096

static char g_header[HEADER_MAX];

static int StartsWith(const char* s, const char* prefix) {
  while (*prefix != '\0') {
    if (*s++ != *prefix++) {
      return 0;
    }
  }
  return 1;
}

static int ParseIp(const char* s, unsigned long* ip) {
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

static long FindBodyStart(const char* data, long len) {
  for (long i = 0; i + 3 < len; ++i) {
    if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' &&
        data[i + 3] == '\n') {
      return i + 4;
    }
  }
  return -1;
}

static int Fail(const char* what, long err) {
  printf("httpget: %s: %s\n", what, strerror(err));
  return 1;
}

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: httpget http[s]://host[:port]/path\n");
    return 2;
  }
  const char* p = argv[1];
  const int tls = StartsWith(p, "https://");
  if (!tls && !StartsWith(p, "http://")) {
    printf("httpget: only http:// and https:// URLs are supported\n");
    return 2;
  }
  p += tls ? 8 : 7;

  char host[HOST_MAX];
  size_t host_len = 0;
  while (*p != '\0' && *p != ':' && *p != '/') {
    if (host_len + 1 == sizeof(host)) {
      printf("httpget: host name too long\n");
      return 2;
    }
    host[host_len++] = *p++;
  }
  host[host_len] = '\0';
  unsigned port = tls ? 443 : 80;
  if (*p == ':') {
    port = 0;
    for (++p; *p >= '0' && *p <= '9'; ++p) {
      port = port * 10 + (unsigned)(*p - '0');
      if (port > 65535) {
        break;
      }
    }
    if (port == 0 || port > 65535 || (*p != '\0' && *p != '/')) {
      printf("httpget: bad port\n");
      return 2;
    }
  }
  const char* path = *p == '\0' ? "/" : p;
  if (host_len == 0 || strlen(path) >= PATH_MAX) {
    printf("httpget: bad URL\n");
    return 2;
  }

  unsigned long ip;
  if (!ParseIp(host, &ip)) {
    long resolved = dns_resolve(host);
    if (resolved < 0) {
      return Fail("resolve", resolved);
    }
    ip = (unsigned long)resolved;
  }
  long fd = tls ? tls_connect(ip, port, host, TIMEOUT_MS)
                : tcp_connect(ip, port, TIMEOUT_MS);
  if (fd < 0) {
    return Fail("connect", fd);
  }

  char request[PATH_MAX + HOST_MAX + 64];
  char* r = request;
  const char* parts[] = {"GET ", path, " HTTP/1.0\r\nHost: ", host,
                         "\r\nConnection: close\r\n\r\n"};
  for (int i = 0; i < 5; ++i) {
    size_t n = strlen(parts[i]);
    memcpy(r, parts[i], n);
    r += n;
  }
  long n = write((int)fd, request, (size_t)(r - request));
  if (n < 0) {
    return Fail("send", errno);
  }

  long header_len = 0;
  int in_body = 0;
  char buf[512];
  while ((n = read((int)fd, buf, sizeof(buf))) > 0) {
    if (in_body) {
      write(1, buf, (size_t)n);
      continue;
    }
    if (header_len + n > HEADER_MAX) {
      printf("httpget: response header too long\n");
      return 1;
    }
    memcpy(g_header + header_len, buf, (size_t)n);
    header_len += n;
    long body = FindBodyStart(g_header, header_len);
    if (body < 0) {
      continue;
    }
    long line = 0;
    while (line < body && g_header[line] != '\r') {
      ++line;
    }
    write(1, g_header, (size_t)line);
    write(1, "\n", 1);
    write(1, g_header + body, (size_t)(header_len - body));
    in_body = 1;
  }
  close((int)fd);
  if (n < 0) {
    return Fail("receive", errno);
  }
  if (!in_body) {
    printf("httpget: no complete response header\n");
    return 1;
  }
  return 0;
}
