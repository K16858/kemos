#pragma once

#include "ulib.h"

// sから1文字を読み、使ったバイト数(1以上)を返す。不正なバイト列はU+FFFDとして1バイト進む
static inline int utf8_decode(const unsigned char* s, int len, unsigned* cp) {
  const unsigned c = s[0];
  int need;
  unsigned value, min;
  if (c < 0x80) {
    *cp = c;
    return 1;
  } else if (c >= 0xc2 && c <= 0xdf) {
    need = 1, min = 0x80, value = c & 0x1f;
  } else if (c >= 0xe0 && c <= 0xef) {
    need = 2, min = 0x800, value = c & 0x0f;
  } else if (c >= 0xf0 && c <= 0xf4) {
    need = 3, min = 0x10000, value = c & 0x07;
  } else {
    *cp = 0xfffd;
    return 1;
  }
  if (len < need + 1) {
    *cp = 0xfffd;
    return 1;
  }
  for (int i = 1; i <= need; ++i) {
    if ((s[i] & 0xc0) != 0x80) {
      *cp = 0xfffd;
      return 1;
    }
    value = value << 6 | (s[i] & 0x3f);
  }
  if (value < min || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
    *cp = 0xfffd;
    return 1;
  }
  *cp = value;
  return need + 1;
}

// 表示幅(セル数)。ASCIIとLatin-1は1固定
static inline int utf8_cells(unsigned cp) {
  return cp < 0x100 ? 1 : (int)cell_width(cp);
}

// 文字の長さ(バイト)。sがUTF-8の継続バイトの途中でないところから始まる前提
static inline int utf8_prev(const unsigned char* s, int at) {
  do {
    --at;
  } while (at > 0 && (s[at] & 0xc0) == 0x80);
  return at;
}
