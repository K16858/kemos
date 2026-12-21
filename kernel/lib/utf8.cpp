#include "lib/utf8.hpp"

namespace {

bool Valid(char32_t cp, char32_t min) {
  return cp >= min && cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff);
}

// 先頭バイトから(続きバイト数, 最小値, 先頭の有効ビット)を決める。不正なら need = -1
void Lead(uint8_t b, int* need, char32_t* min, char32_t* bits) {
  if (b >= 0xc2 && b <= 0xdf) {
    *need = 1, *min = 0x80, *bits = b & 0x1f;
  } else if (b >= 0xe0 && b <= 0xef) {
    *need = 2, *min = 0x800, *bits = b & 0x0f;
  } else if (b >= 0xf0 && b <= 0xf4) {
    *need = 3, *min = 0x10000, *bits = b & 0x07;
  } else {
    *need = -1;
  }
}

}  // namespace

size_t Utf8Encode(char32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xc0 | cp >> 6);
    out[1] = static_cast<char>(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xe0 | cp >> 12);
    out[1] = static_cast<char>(0x80 | (cp >> 6 & 0x3f));
    out[2] = static_cast<char>(0x80 | (cp & 0x3f));
    return 3;
  }
  out[0] = static_cast<char>(0xf0 | cp >> 18);
  out[1] = static_cast<char>(0x80 | (cp >> 12 & 0x3f));
  out[2] = static_cast<char>(0x80 | (cp >> 6 & 0x3f));
  out[3] = static_cast<char>(0x80 | (cp & 0x3f));
  return 4;
}

size_t Utf8Decode(const char* s, size_t len, char32_t* cp) {
  const uint8_t first = static_cast<uint8_t>(s[0]);
  if (first < 0x80) {
    *cp = first;
    return 1;
  }
  int need;
  char32_t min, value;
  Lead(first, &need, &min, &value);
  if (need < 0 || len < static_cast<size_t>(need) + 1) {
    *cp = kReplacementChar;
    return 1;
  }
  for (int i = 1; i <= need; ++i) {
    const uint8_t b = static_cast<uint8_t>(s[i]);
    if ((b & 0xc0) != 0x80) {
      *cp = kReplacementChar;
      return 1;
    }
    value = value << 6 | (b & 0x3f);
  }
  if (!Valid(value, min)) {
    *cp = kReplacementChar;
    return 1;
  }
  *cp = value;
  return need + 1;
}

int Utf8Decoder::Feed(uint8_t byte, char32_t out[2]) {
  int count = 0;
  if (need_ > 0) {
    if ((byte & 0xc0) == 0x80) {
      cp_ = cp_ << 6 | (byte & 0x3f);
      if (--need_ == 0) {
        out[count++] = Valid(cp_, min_) ? cp_ : kReplacementChar;
      }
      return count;
    }
    need_ = 0;
    out[count++] = kReplacementChar;
  }
  if (byte < 0x80) {
    out[count++] = byte;
    return count;
  }
  Lead(byte, &need_, &min_, &cp_);
  if (need_ < 0) {
    need_ = 0;
    out[count++] = kReplacementChar;
  }
  return count;
}
