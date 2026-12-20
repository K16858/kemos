#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "numeric.h"

#define F_LEFT 1
#define F_PLUS 2
#define F_SPACE 4
#define F_ALT 8
#define F_ZERO 16
#define F_UPPER 32

#define FLOAT_BUF 512
#define FLOAT_PREC_MAX 60
#define DIGITS_MAX 80

struct Sink {
  void (*put)(struct Sink* sink, char c);
  char* buf;
  size_t cap;
  FILE* file;
  int len;
};

static void Put(struct Sink* sink, char c) {
  sink->put(sink, c);
  ++sink->len;
}

static void PutRepeat(struct Sink* sink, char c, int n) {
  for (; n > 0; --n) {
    Put(sink, c);
  }
}

static void PutBytes(struct Sink* sink, const char* s, int n) {
  for (int i = 0; i < n; ++i) {
    Put(sink, s[i]);
  }
}

// body: 符号と接頭辞(prefix)の後に続く本体。widthに揃える
static void PutField(struct Sink* sink, int flags, int width, const char* prefix,
                     int prefix_len, int zeros, const char* body, int body_len) {
  const int total = prefix_len + zeros + body_len;
  const int pad = width > total ? width - total : 0;
  if (!(flags & (F_LEFT | F_ZERO))) {
    PutRepeat(sink, ' ', pad);
  }
  PutBytes(sink, prefix, prefix_len);
  if ((flags & F_ZERO) && !(flags & F_LEFT)) {
    PutRepeat(sink, '0', pad);
  }
  PutRepeat(sink, '0', zeros);
  PutBytes(sink, body, body_len);
  if (flags & F_LEFT) {
    PutRepeat(sink, ' ', pad);
  }
}

static void FormatInteger(struct Sink* sink, int flags, int width, int prec,
                          unsigned long long value, int is_signed, int negative,
                          unsigned base) {
  const char* digits = flags & F_UPPER ? "0123456789ABCDEF" : "0123456789abcdef";
  char tmp[24];
  int n = 0;
  while (value != 0) {
    tmp[n++] = digits[value % base];
    value /= base;
  }
  char prefix[3];
  int prefix_len = 0;
  if (is_signed) {
    if (negative) {
      prefix[prefix_len++] = '-';
    } else if (flags & F_PLUS) {
      prefix[prefix_len++] = '+';
    } else if (flags & F_SPACE) {
      prefix[prefix_len++] = ' ';
    }
  } else if ((flags & F_ALT) && base == 16 && n > 0) {
    prefix[prefix_len++] = '0';
    prefix[prefix_len++] = flags & F_UPPER ? 'X' : 'x';
  }
  int zeros = prec > n ? prec - n : 0;
  if ((flags & F_ALT) && base == 8 && zeros == 0 && (n == 0 || tmp[n - 1] != '0')) {
    zeros = 1;
  }
  if (prec == 0 && n == 0 && zeros == 0 && !((flags & F_ALT) && base == 8)) {
    PutField(sink, flags & ~F_ZERO, width, prefix, prefix_len, 0, "", 0);
    return;
  }
  if (n == 0 && zeros == 0) {
    tmp[n++] = '0';
  }
  char body[24];
  for (int i = 0; i < n; ++i) {
    body[i] = tmp[n - 1 - i];
  }
  PutField(sink, prec >= 0 ? flags & ~F_ZERO : flags, width, prefix, prefix_len,
           zeros, body, n);
}

// v>0 を x in [1,10) と指数eに分ける
static long double Normalize(long double v, int* e) {
  *e = 0;
  if (v >= 10) {
    for (int k = POW10_STEPS - 1; k >= 0; --k) {
      if (v >= Pow10Step(k)) {
        v /= Pow10Step(k);
        *e += 1 << k;
      }
    }
  } else if (v < 1) {
    for (int k = POW10_STEPS - 1; k >= 0; --k) {
      if (v * Pow10Step(k) < 10) {
        v *= Pow10Step(k);
        *e -= 1 << k;
      }
    }
  }
  return v;
}

// vを有効数字count桁へ丸める。digitsへ0..9を書き、10進指数を*eに返す
static void RoundDigits(long double v, int count, char* digits, int* e) {
  memset(digits, 0, DIGITS_MAX);
  *e = 0;
  if (count > DIGITS_MAX - 1) {
    count = DIGITS_MAX - 1;
  }
  if (v == 0) {
    return;
  }
  long double x = Normalize(v, e);
  for (int i = 0; i < count; ++i) {
    const int d = (int)x;
    digits[i] = (char)d;
    x = (x - d) * 10;
  }
  if ((int)x >= 5) {
    int i = count - 1;
    for (; i >= 0 && digits[i] == 9; --i) {
      digits[i] = 0;
    }
    if (i >= 0) {
      ++digits[i];
    } else {
      digits[0] = 1;
      ++*e;
    }
  }
}

static int FixedBody(char* out, long double v, int prec, int alt) {
  char digits[DIGITS_MAX];
  int e = 0;
  if (v == 0) {
    memset(digits, 0, DIGITS_MAX);
  } else {
    int lead;
    (void)Normalize(v, &lead);
    const int count = lead + 1 + prec;
    if (count < 0) {
      memset(digits, 0, DIGITS_MAX);
    } else {
      RoundDigits(v, count, digits, &e);
    }
  }
  int n = 0;
  for (int i = e > 0 ? e : 0; i >= -prec; --i) {
    const int index = e - i;
    out[n++] = (char)('0' + (index >= 0 && index < DIGITS_MAX ? digits[index] : 0));
    if (i == 0 && (prec > 0 || alt)) {
      out[n++] = '.';
    }
  }
  return n;
}

static int ExpBody(char* out, long double v, int prec, int alt, int upper) {
  char digits[DIGITS_MAX];
  int e;
  if (prec > DIGITS_MAX - 2) {
    prec = DIGITS_MAX - 2;
  }
  RoundDigits(v, prec + 1, digits, &e);
  int n = 0;
  out[n++] = (char)('0' + digits[0]);
  if (prec > 0 || alt) {
    out[n++] = '.';
  }
  for (int i = 1; i <= prec; ++i) {
    out[n++] = (char)('0' + digits[i]);
  }
  out[n++] = upper ? 'E' : 'e';
  out[n++] = e < 0 ? '-' : '+';
  const int a = e < 0 ? -e : e;
  if (a >= 1000) {
    out[n++] = (char)('0' + a / 1000);
  }
  if (a >= 100) {
    out[n++] = (char)('0' + a / 100 % 10);
  }
  out[n++] = (char)('0' + a / 10 % 10);
  out[n++] = (char)('0' + a % 10);
  return n;
}

static int StripZeros(char* out, int n) {
  int dot = -1;
  int end = n;
  for (int i = 0; i < n; ++i) {
    if (out[i] == '.') {
      dot = i;
    } else if (out[i] == 'e' || out[i] == 'E') {
      end = i;
      break;
    }
  }
  if (dot < 0) {
    return n;
  }
  int cut = end;
  while (cut > dot + 1 && out[cut - 1] == '0') {
    --cut;
  }
  if (cut == dot + 1) {
    --cut;
  }
  memmove(out + cut, out + end, (size_t)(n - end));
  return n - (end - cut);
}

static void FormatFloat(struct Sink* sink, int flags, int width, int prec,
                        long double v, char conv) {
  const int upper = conv < 'a';
  const char lower = (char)(upper ? conv + 'a' - 'A' : conv);
  const int negative = __builtin_signbit(v);
  char prefix[1];
  int prefix_len = 0;
  if (negative) {
    prefix[prefix_len++] = '-';
  } else if (flags & F_PLUS) {
    prefix[prefix_len++] = '+';
  } else if (flags & F_SPACE) {
    prefix[prefix_len++] = ' ';
  }
  if (negative) {
    v = -v;
  }
  char body[FLOAT_BUF];
  int n;
  if (v != v || v - v != 0) {
    const char* text = v != v ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
    PutField(sink, flags & ~F_ZERO, width, prefix, prefix_len, 0, text, 3);
    return;
  }
  if (prec < 0) {
    prec = 6;
  }
  if (prec > FLOAT_PREC_MAX) {
    prec = FLOAT_PREC_MAX;
  }
  if (lower == 'f') {
    n = FixedBody(body, v, prec, flags & F_ALT);
  } else if (lower == 'e') {
    n = ExpBody(body, v, prec, flags & F_ALT, upper);
  } else {
    const int p = prec == 0 ? 1 : prec;
    char digits[DIGITS_MAX];
    int e = 0;
    if (v != 0) {
      RoundDigits(v, p, digits, &e);
    }
    if (e >= -4 && e < p) {
      n = FixedBody(body, v, p - 1 - e, flags & F_ALT);
    } else {
      n = ExpBody(body, v, p - 1, flags & F_ALT, upper);
    }
    if (!(flags & F_ALT)) {
      n = StripZeros(body, n);
    }
  }
  PutField(sink, flags, width, prefix, prefix_len, 0, body, n);
}

static void FormatString(struct Sink* sink, int flags, int width, int prec,
                         const char* s) {
  int n = 0;
  while ((prec < 0 || n < prec) && s[n] != '\0') {
    ++n;
  }
  PutField(sink, flags & ~F_ZERO, width, "", 0, 0, s, n);
}

static int Format(struct Sink* sink, const char* format, va_list args) {
  for (const char* p = format; *p != '\0'; ++p) {
    if (*p != '%') {
      Put(sink, *p);
      continue;
    }
    ++p;
    int flags = 0;
    for (;; ++p) {
      if (*p == '-') {
        flags |= F_LEFT;
      } else if (*p == '+') {
        flags |= F_PLUS;
      } else if (*p == ' ') {
        flags |= F_SPACE;
      } else if (*p == '#') {
        flags |= F_ALT;
      } else if (*p == '0') {
        flags |= F_ZERO;
      } else {
        break;
      }
    }
    int width = 0;
    if (*p == '*') {
      width = va_arg(args, int);
      if (width < 0) {
        flags |= F_LEFT;
        width = -width;
      }
      ++p;
    } else {
      while (*p >= '0' && *p <= '9') {
        width = width * 10 + (*p++ - '0');
      }
    }
    int prec = -1;
    if (*p == '.') {
      ++p;
      prec = 0;
      if (*p == '*') {
        prec = va_arg(args, int);
        ++p;
      } else {
        while (*p >= '0' && *p <= '9') {
          prec = prec * 10 + (*p++ - '0');
        }
      }
    }
    int size = 0;  // -2 hh, -1 h, 0 int, 1 l, 2 ll/j/z/t, 3 L
    for (;; ++p) {
      if (*p == 'h') {
        size = size == -1 ? -2 : -1;
      } else if (*p == 'l') {
        size = size == 1 ? 2 : 1;
      } else if (*p == 'z' || *p == 'j' || *p == 't') {
        size = 2;
      } else if (*p == 'L') {
        size = 3;
      } else {
        break;
      }
    }
    switch (*p) {
      case 'd':
      case 'i': {
        long long v = size >= 1 ? va_arg(args, long long) : va_arg(args, int);
        if (size == -1) {
          v = (short)v;
        } else if (size == -2) {
          v = (signed char)v;
        }
        FormatInteger(sink, flags, width, prec,
                      v < 0 ? -(unsigned long long)v : (unsigned long long)v, 1,
                      v < 0, 10);
        break;
      }
      case 'u':
      case 'x':
      case 'X':
      case 'o': {
        unsigned long long v = size >= 1 ? va_arg(args, unsigned long long)
                                         : va_arg(args, unsigned);
        if (size == -1) {
          v = (unsigned short)v;
        } else if (size == -2) {
          v = (unsigned char)v;
        }
        FormatInteger(sink, *p == 'X' ? flags | F_UPPER : flags, width, prec, v,
                      0, 0, *p == 'u' ? 10 : *p == 'o' ? 8 : 16);
        break;
      }
      case 'p': {
        const uintptr_t v = (uintptr_t)va_arg(args, void*);
        if (v == 0) {
          FormatString(sink, flags, width, -1, "(nil)");
        } else {
          FormatInteger(sink, flags | F_ALT, width, prec, v, 0, 0, 16);
        }
        break;
      }
      case 'c': {
        const char c = (char)va_arg(args, int);
        PutField(sink, flags & ~F_ZERO, width, "", 0, 0, &c, 1);
        break;
      }
      case 's': {
        const char* s = va_arg(args, const char*);
        FormatString(sink, flags, width, prec, s != NULL ? s : "(null)");
        break;
      }
      case 'f':
      case 'F':
      case 'e':
      case 'E':
      case 'g':
      case 'G': {
        const double v = size == 3 ? (double)va_arg(args, long double)
                                   : va_arg(args, double);
        FormatFloat(sink, flags, width, prec, v, *p);
        break;
      }
      case '%':
        Put(sink, '%');
        break;
      case '\0':
        --p;
        break;
      default:
        Put(sink, '%');
        Put(sink, *p);
        break;
    }
  }
  return sink->len;
}

static void PutBuffer(struct Sink* sink, char c) {
  if ((size_t)sink->len + 1 < sink->cap) {
    sink->buf[sink->len] = c;
  }
}

static void PutFile(struct Sink* sink, char c) { fputc(c, sink->file); }

int vsnprintf(char* out, size_t size, const char* format, va_list args) {
  struct Sink sink = {PutBuffer, out, size, NULL, 0};
  Format(&sink, format, args);
  if (size > 0) {
    out[(size_t)sink.len < size ? (size_t)sink.len : size - 1] = '\0';
  }
  return sink.len;
}

int vsprintf(char* out, const char* format, va_list args) {
  return vsnprintf(out, (size_t)-1 >> 1, format, args);
}

int vfprintf(FILE* f, const char* format, va_list args) {
  struct Sink sink = {PutFile, NULL, 0, f, 0};
  return Format(&sink, format, args);
}

int vprintf(const char* format, va_list args) {
  return vfprintf(stdout, format, args);
}

int snprintf(char* out, size_t size, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int n = vsnprintf(out, size, format, args);
  va_end(args);
  return n;
}

int sprintf(char* out, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int n = vsprintf(out, format, args);
  va_end(args);
  return n;
}

int fprintf(FILE* f, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int n = vfprintf(f, format, args);
  va_end(args);
  return n;
}

int printf(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int n = vfprintf(stdout, format, args);
  va_end(args);
  return n;
}
