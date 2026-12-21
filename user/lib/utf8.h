#pragma once

#include <string.h>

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

static inline int utf8_encode(char* dst, unsigned cp) {
  if (cp < 0x80) {
    dst[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    dst[0] = (char)(0xc0 | cp >> 6);
    dst[1] = (char)(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    dst[0] = (char)(0xe0 | cp >> 12);
    dst[1] = (char)(0x80 | (cp >> 6 & 0x3f));
    dst[2] = (char)(0x80 | (cp & 0x3f));
    return 3;
  }
  dst[0] = (char)(0xf0 | cp >> 18);
  dst[1] = (char)(0x80 | (cp >> 12 & 0x3f));
  dst[2] = (char)(0x80 | (cp >> 6 & 0x3f));
  dst[3] = (char)(0x80 | (cp & 0x3f));
  return 4;
}

static inline int utf8_str_cells(const char* s) {
  int cells = 0;
  const int len = (int)strlen(s);
  for (int i = 0; i < len;) {
    unsigned cp;
    i += utf8_decode((const unsigned char*)s + i, len - i, &cp);
    cells += utf8_cells(cp);
  }
  return cells;
}

// srcの先頭から表示幅max_cellsに収まる分だけをdstへ写し、NUL終端する。幅を返す
static inline int utf8_copy_cells(char* dst, const char* src, int max_cells) {
  int cells = 0;
  int n = 0;
  const int len = (int)strlen(src);
  for (int i = 0; i < len;) {
    unsigned cp;
    const int used = utf8_decode((const unsigned char*)src + i, len - i, &cp);
    if (cells + utf8_cells(cp) > max_cells) {
      break;
    }
    cells += utf8_cells(cp);
    memcpy(dst + n, src + i, (size_t)used);
    n += used;
    i += used;
  }
  dst[n] = '\0';
  return cells;
}

// 先頭バイトlead(0xc0以上)の続きをnext()で読み、コードポイントを返す。入力が尽きれば-1、不正なら0
static inline int utf8_read_rest(int lead, int (*next)(void)) {
  unsigned char bytes[4] = {(unsigned char)lead};
  const int total = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
  for (int i = 1; i < total; ++i) {
    const int c = next();
    if (c < 0) {
      return -1;
    }
    bytes[i] = (unsigned char)c;
  }
  unsigned cp;
  return utf8_decode(bytes, total, &cp) == total ? (int)cp : 0;
}
