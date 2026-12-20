#pragma once

inline bool ParseHexField(const char** s, unsigned max, unsigned* value) {
  unsigned v = 0;
  const char* p = *s;
  for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'); ++p) {
    v = v * 16 + (*p <= '9' ? *p - '0' : *p - 'a' + 10);
    if (v > max) {
      return false;
    }
  }
  if (p == *s) {
    return false;
  }
  *s = p;
  *value = v;
  return true;
}

// "bb:dd.f" (hex). Advances *s past it.
inline bool ParseBdf(const char** s, unsigned* bus, unsigned* dev,
                     unsigned* fn) {
  return ParseHexField(s, 0xff, bus) && *(*s)++ == ':' &&
         ParseHexField(s, 0x1f, dev) && *(*s)++ == '.' &&
         ParseHexField(s, 7, fn);
}
