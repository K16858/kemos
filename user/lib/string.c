#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>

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

int strncmp(const char* a, const char* b, size_t n) {
  for (; n > 0; --n, ++a, ++b) {
    if (*a != *b || *a == '\0') {
      return (unsigned char)*a - (unsigned char)*b;
    }
  }
  return 0;
}

int strcasecmp(const char* a, const char* b) {
  while (*a != '\0' && tolower(*a) == tolower(*b)) {
    ++a;
    ++b;
  }
  return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char* a, const char* b, size_t n) {
  for (; n > 0; --n, ++a, ++b) {
    if (tolower(*a) != tolower(*b) || *a == '\0') {
      return tolower((unsigned char)*a) - tolower((unsigned char)*b);
    }
  }
  return 0;
}

char* strcpy(char* dst, const char* src) {
  char* d = dst;
  while ((*d++ = *src++) != '\0') {
  }
  return dst;
}

char* strncpy(char* dst, const char* src, size_t n) {
  size_t i = 0;
  for (; i < n && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  for (; i < n; ++i) {
    dst[i] = '\0';
  }
  return dst;
}

char* strcat(char* dst, const char* src) {
  strcpy(dst + strlen(dst), src);
  return dst;
}

char* strncat(char* dst, const char* src, size_t n) {
  char* d = dst + strlen(dst);
  for (; n > 0 && *src != '\0'; --n) {
    *d++ = *src++;
  }
  *d = '\0';
  return dst;
}

char* strchr(const char* s, int c) {
  for (;; ++s) {
    if (*s == (char)c) {
      return (char*)s;
    }
    if (*s == '\0') {
      return NULL;
    }
  }
}

char* strrchr(const char* s, int c) {
  const char* last = NULL;
  for (;; ++s) {
    if (*s == (char)c) {
      last = s;
    }
    if (*s == '\0') {
      return (char*)last;
    }
  }
}

char* strstr(const char* haystack, const char* needle) {
  const size_t n = strlen(needle);
  for (; *haystack != '\0'; ++haystack) {
    if (strncmp(haystack, needle, n) == 0) {
      return (char*)haystack;
    }
  }
  return n == 0 ? (char*)haystack : NULL;
}

size_t strspn(const char* s, const char* accept) {
  size_t n = 0;
  while (s[n] != '\0' && strchr(accept, s[n]) != NULL) {
    ++n;
  }
  return n;
}

size_t strcspn(const char* s, const char* reject) {
  size_t n = 0;
  while (s[n] != '\0' && strchr(reject, s[n]) == NULL) {
    ++n;
  }
  return n;
}

char* strpbrk(const char* s, const char* accept) {
  s += strcspn(s, accept);
  return *s != '\0' ? (char*)s : NULL;
}

char* strdup(const char* s) {
  const size_t n = strlen(s) + 1;
  char* copy = malloc(n);
  return copy != NULL ? memcpy(copy, s, n) : NULL;
}

void* memset(void* dst, int c, size_t n) {
  void* d = dst;
  __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
  return dst;
}

void* memcpy(void* dst, const void* src, size_t n) {
  void* d = dst;
  __asm__ volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
  return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
  if ((char*)dst <= (const char*)src) {
    return memcpy(dst, src, n);
  }
  while (n-- > 0) {
    ((char*)dst)[n] = ((const char*)src)[n];
  }
  return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
  const unsigned char* x = a;
  const unsigned char* y = b;
  for (; n > 0; --n, ++x, ++y) {
    if (*x != *y) {
      return *x - *y;
    }
  }
  return 0;
}

void* memchr(const void* s, int c, size_t n) {
  const unsigned char* p = s;
  for (; n > 0; --n, ++p) {
    if (*p == (unsigned char)c) {
      return (void*)p;
    }
  }
  return NULL;
}

const char* strerror(int err) {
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
    case EDOM:
      return "argument out of domain";
    case ERANGE:
      return "result out of range";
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
