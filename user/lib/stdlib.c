#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "numeric.h"

#define ATEXIT_MAX 16

static void (*exit_handlers[ATEXIT_MAX])(void);
static int exit_handler_count;
static unsigned long long rand_state = 1;

int atexit(void (*fn)(void)) {
  if (exit_handler_count == ATEXIT_MAX) {
    return -1;
  }
  exit_handlers[exit_handler_count++] = fn;
  return 0;
}

void exit(int code) {
  while (exit_handler_count > 0) {
    exit_handlers[--exit_handler_count]();
  }
  fflush(NULL);
  _exit(code);
}

void abort(void) { _exit(134); }

int abs(int v) { return v < 0 ? -v : v; }

long labs(long v) { return v < 0 ? -v : v; }

char* getenv(const char* name) {
  (void)name;
  return NULL;
}

int rand(void) {
  rand_state = rand_state * 6364136223846793005ull + 1442695040888963407ull;
  return (int)(rand_state >> 33);
}

void srand(unsigned seed) { rand_state = seed; }

static unsigned long long ParseInteger(const char* s, char** end, int base,
                                       int* negative, int* overflow) {
  const char* p = s;
  while (isspace((unsigned char)*p)) {
    ++p;
  }
  *negative = 0;
  *overflow = 0;
  if (*p == '-' || *p == '+') {
    *negative = *p == '-';
    ++p;
  }
  if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
      isxdigit((unsigned char)p[2])) {
    p += 2;
    base = 16;
  } else if (base == 0) {
    base = p[0] == '0' ? 8 : 10;
  }
  unsigned long long value = 0;
  const char* digits = p;
  for (;; ++p) {
    int d;
    if (isdigit((unsigned char)*p)) {
      d = *p - '0';
    } else if (isalpha((unsigned char)*p)) {
      d = tolower((unsigned char)*p) - 'a' + 10;
    } else {
      break;
    }
    if (d >= base) {
      break;
    }
    if (value > ((unsigned long long)-1 - d) / (unsigned)base) {
      *overflow = 1;
    }
    value = value * (unsigned)base + (unsigned)d;
  }
  if (end != NULL) {
    *end = (char*)(p == digits ? s : p);
  }
  return value;
}

unsigned long long strtoull(const char* s, char** end, int base) {
  int negative, overflow;
  const unsigned long long v = ParseInteger(s, end, base, &negative, &overflow);
  if (overflow) {
    errno = ERANGE;
    return (unsigned long long)-1;
  }
  return negative ? -v : v;
}

long long strtoll(const char* s, char** end, int base) {
  int negative, overflow;
  const unsigned long long v = ParseInteger(s, end, base, &negative, &overflow);
  const unsigned long long limit = 1ull << 63;
  if (overflow || v > limit || (!negative && v == limit)) {
    errno = ERANGE;
    return negative ? (long long)limit : (long long)(limit - 1);
  }
  return negative ? (long long)-v : (long long)v;
}

unsigned long strtoul(const char* s, char** end, int base) {
  return strtoull(s, end, base);
}

long strtol(const char* s, char** end, int base) {
  return strtoll(s, end, base);
}

int atoi(const char* s) { return (int)strtol(s, NULL, 10); }

long atol(const char* s) { return strtol(s, NULL, 10); }

static void Swap(char* a, char* b, size_t size) {
  for (; size > 0; --size, ++a, ++b) {
    const char t = *a;
    *a = *b;
    *b = t;
  }
}

static void SiftDown(char* base, size_t size, size_t root, size_t count,
                     int (*compare)(const void*, const void*)) {
  for (;;) {
    size_t child = 2 * root + 1;
    if (child >= count) {
      return;
    }
    if (child + 1 < count &&
        compare(base + child * size, base + (child + 1) * size) < 0) {
      ++child;
    }
    if (compare(base + root * size, base + child * size) >= 0) {
      return;
    }
    Swap(base + root * size, base + child * size, size);
    root = child;
  }
}

void qsort(void* base, size_t count, size_t size,
           int (*compare)(const void*, const void*)) {
  char* b = base;
  for (size_t i = count / 2; i > 0; --i) {
    SiftDown(b, size, i - 1, count, compare);
  }
  for (size_t i = count; i > 1; --i) {
    Swap(b, b + (i - 1) * size, size);
    SiftDown(b, size, 0, i - 1, compare);
  }
}

void* bsearch(const void* key, const void* base, size_t count, size_t size,
              int (*compare)(const void*, const void*)) {
  const char* b = base;
  while (count > 0) {
    const size_t mid = count / 2;
    const int c = compare(key, b + mid * size);
    if (c == 0) {
      return (void*)(b + mid * size);
    }
    if (c > 0) {
      b += (mid + 1) * size;
      count -= mid + 1;
    } else {
      count = mid;
    }
  }
  return NULL;
}

long double Pow10Step(int k) {
  static long double table[POW10_STEPS];
  if (table[0] == 0) {
    table[0] = 10;
    for (int i = 1; i < POW10_STEPS; ++i) {
      table[i] = table[i - 1] * table[i - 1];
    }
  }
  return table[k];
}

static long double Pow10(int n) {
  long double r = 1;
  for (int k = 0; n > 0 && k < POW10_STEPS; ++k, n >>= 1) {
    if (n & 1) {
      r *= Pow10Step(k);
    }
  }
  return r;
}

long double strtold(const char* s, char** end) {
  const char* p = s;
  while (isspace((unsigned char)*p)) {
    ++p;
  }
  int negative = 0;
  if (*p == '-' || *p == '+') {
    negative = *p == '-';
    ++p;
  }
  unsigned long long mantissa = 0;
  int exponent = 0;
  int any = 0;
  for (; isdigit((unsigned char)*p); ++p, any = 1) {
    if (mantissa <= ((unsigned long long)-1 - 9) / 10) {
      mantissa = mantissa * 10 + (unsigned)(*p - '0');
    } else {
      ++exponent;
    }
  }
  if (*p == '.') {
    ++p;
    for (; isdigit((unsigned char)*p); ++p, any = 1) {
      if (mantissa <= ((unsigned long long)-1 - 9) / 10) {
        mantissa = mantissa * 10 + (unsigned)(*p - '0');
        --exponent;
      }
    }
  }
  
  if (!any) {
    if (end != NULL) {
      *end = (char*)s;
    }
    return 0;
  }
  if (*p == 'e' || *p == 'E') {
    const char* q = p + 1;
    int exp_negative = 0;
    if (*q == '-' || *q == '+') {
      exp_negative = *q == '-';
      ++q;
    }
    if (isdigit((unsigned char)*q)) {
      int e = 0;
      for (; isdigit((unsigned char)*q); ++q) {
        if (e < 100000) {
          e = e * 10 + (*q - '0');
        }
      }
      exponent += exp_negative ? -e : e;
      p = q;
    }
  }
  if (end != NULL) {
    *end = (char*)p;
  }
  long double v = (long double)mantissa;
  if (v != 0) {
    if (exponent > 5000) {
      exponent = 5000;
    } else if (exponent < -5000) {
      exponent = -5000;
    }
    v = exponent < 0 ? v / Pow10(-exponent) : v * Pow10(exponent);
  }
  return negative ? -v : v;
}

double strtod(const char* s, char** end) { return (double)strtold(s, end); }

float strtof(const char* s, char** end) { return (float)strtold(s, end); }

double atof(const char* s) { return strtod(s, NULL); }

char* realpath(const char* path, char* resolved) {
  char* out = resolved != NULL ? resolved : malloc(strlen(path) + 258);
  if (out == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  size_t len = 0;
  if (path[0] != '/') {
    if (getcwd(out, 256) == NULL) {
      if (resolved == NULL) {
        free(out);
      }
      return NULL;
    }
    len = out[1] != '\0' ? strlen(out) : 0;
  }
  for (const char* p = path; *p != '\0';) {
    while (*p == '/') {
      ++p;
    }
    const char* name = p;
    while (*p != '\0' && *p != '/') {
      ++p;
    }
    const size_t n = (size_t)(p - name);
    if (n == 0 || (n == 1 && name[0] == '.')) {
      continue;
    }
    if (n == 2 && name[0] == '.' && name[1] == '.') {
      while (len > 0 && out[len - 1] != '/') {
        --len;
      }
      len = len > 0 ? len - 1 : 0;
      continue;
    }
    out[len++] = '/';
    memcpy(out + len, name, n);
    len += n;
  }
  if (len == 0) {
    out[len++] = '/';
  }
  out[len] = '\0';
  struct stat st;
  if (stat(out, &st) != 0) {
    if (resolved == NULL) {
      free(out);
    }
    return NULL;
  }
  return out;
}
