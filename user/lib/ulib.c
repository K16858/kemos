#include "ulib.h"

#include <stdarg.h>

void exit(int code) {
  syscall3(SYS_EXIT, code, 0, 0);
  for (;;) {
  }
}

long write(int fd, const void* buf, size_t len) {
  return syscall3(SYS_WRITE, fd, (long)buf, (long)len);
}

long read(int fd, void* buf, size_t len) {
  return syscall3(SYS_READ, fd, (long)buf, (long)len);
}

long getpid(void) { return syscall3(SYS_GETPID, 0, 0, 0); }

long sleep_ms(unsigned long ms) {
  return syscall3(SYS_SLEEP_MS, (long)ms, 0, 0);
}

unsigned long uptime_ms(void) {
  return (unsigned long)syscall3(SYS_UPTIME_MS, 0, 0, 0);
}

long open(const char* path, int flags) {
  return syscall3(SYS_OPEN, (long)path, flags, 0);
}

long close(int fd) { return syscall3(SYS_CLOSE, fd, 0, 0); }

long lseek(int fd, unsigned long offset) {
  return syscall3(SYS_LSEEK, fd, (long)offset, 0);
}

long stat(const char* path, struct UserStat* st) {
  return syscall3(SYS_STAT, (long)path, (long)st, 0);
}

long readdir(int fd, struct UserDirent* entry) {
  return syscall3(SYS_READDIR, fd, (long)entry, 0);
}

long mkdir(const char* path) { return syscall3(SYS_MKDIR, (long)path, 0, 0); }

long unlink(const char* path) { return syscall3(SYS_UNLINK, (long)path, 0, 0); }

long spawn(const char* path, const char* const* argv) {
  return syscall3(SYS_SPAWN, (long)path, (long)argv, 0);
}

long wait(long pid) { return syscall3(SYS_WAIT, pid, 0, 0); }

long dns_resolve(const char* name) {
  return syscall3(SYS_DNS_RESOLVE, (long)name, 0, 0);
}

long tcp_connect(unsigned long ip, unsigned port, unsigned long timeout_ms) {
  return syscall3(SYS_TCP_CONNECT, (long)ip, (long)port, (long)timeout_ms);
}

long tls_connect(unsigned long ip, unsigned port, const char* host,
                 unsigned long timeout_ms) {
  return syscall4(SYS_TLS_CONNECT, (long)ip, (long)port, (long)host,
                  (long)timeout_ms);
}

long svc_heartbeat(void) { return syscall3(SYS_SVC_HEARTBEAT, 0, 0, 0); }

const char* strerror(long err) {
  switch (err < 0 ? -err : err) {
    case 0:
      return "ok";
    case EPERM:
      return "operation not permitted";
    case ENOENT:
      return "no such file or directory";
    case EINTR:
      return "interrupted";
    case EIO:
      return "i/o error";
    case EBADF:
      return "bad file descriptor";
    case ECHILD:
      return "no such child process";
    case EAGAIN:
      return "resource temporarily unavailable";
    case ENOMEM:
      return "out of memory";
    case EACCES:
      return "permission denied (certificate rejected)";
    case EFAULT:
      return "bad address";
    case EBUSY:
      return "busy";
    case EEXIST:
      return "already exists";
    case ENOTDIR:
      return "not a directory";
    case EISDIR:
      return "is a directory";
    case EINVAL:
      return "invalid argument";
    case EMFILE:
      return "too many open files";
    case ENOSPC:
      return "no space left";
    case EPIPE:
      return "connection closed";
    case ENOSYS:
      return "no such system call";
    case ENOTEMPTY:
      return "directory not empty";
    case EPROTO:
      return "TLS handshake failed";
    case ENETUNREACH:
      return "network unreachable";
    case ECONNRESET:
      return "connection reset or refused";
    case ETIMEDOUT:
      return "timed out";
    case EHOSTUNREACH:
      return "host unreachable";
  }
  return "unknown error";
}

size_t strlen(const char* s) {
  size_t n = 0;
  while (s[n] != '\0') {
    ++n;
  }
  return n;
}

int strcmp(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return (unsigned char)*a - (unsigned char)*b;
}

void* memset(void* dst, int c, size_t n) {
  unsigned char* d = dst;
  while (n-- > 0) {
    *d++ = (unsigned char)c;
  }
  return dst;
}

void* memcpy(void* dst, const void* src, size_t n) {
  unsigned char* d = dst;
  const unsigned char* s = src;
  while (n-- > 0) {
    *d++ = *s++;
  }
  return dst;
}

static int FormatUnsigned(char* out, unsigned long value, unsigned base) {
  char tmp[24];
  int n = 0;
  do {
    tmp[n++] = "0123456789abcdef"[value % base];
    value /= base;
  } while (value != 0);
  for (int i = 0; i < n; ++i) {
    out[i] = tmp[n - 1 - i];
  }
  return n;
}

int printf(const char* format, ...) {
  char buf[256];
  size_t len = 0;
  va_list args;
  va_start(args, format);
  for (const char* p = format; *p != '\0' && len + 24 < sizeof(buf); ++p) {
    if (*p != '%') {
      buf[len++] = *p;
      continue;
    }
    ++p;
    int is_long = 0;
    if (*p == 'l') {
      is_long = 1;
      ++p;
    }
    switch (*p) {
      case 's': {
        const char* s = va_arg(args, const char*);
        while (*s != '\0' && len + 24 < sizeof(buf)) {
          buf[len++] = *s++;
        }
        break;
      }
      case 'c':
        buf[len++] = (char)va_arg(args, int);
        break;
      case 'd': {
        long v = is_long ? va_arg(args, long) : va_arg(args, int);
        if (v < 0) {
          buf[len++] = '-';
          v = -v;
        }
        len += FormatUnsigned(buf + len, (unsigned long)v, 10);
        break;
      }
      case 'u':
      case 'x': {
        unsigned long v =
            is_long ? va_arg(args, unsigned long) : va_arg(args, unsigned);
        len += FormatUnsigned(buf + len, v, *p == 'u' ? 10 : 16);
        break;
      }
      case '%':
        buf[len++] = '%';
        break;
      case '\0':
        --p;
        break;
      default:
        buf[len++] = '%';
        buf[len++] = *p;
        break;
    }
  }
  va_end(args);
  write(1, buf, len);
  return (int)len;
}
