#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"
#include "utf8.h"

enum {
  kKeyUp = 0x110000,
  kKeyDown,
  kKeyHome,
  kKeyEnd,
  kKeyPageUp,
  kKeyPageDown,
  kKeyEsc,
  kTabWidth = 8,
  kMaxInput = 16 << 20,
  kMaxCols = 256,
  kMaxRows = 64,
  kMaxRowBytes = kMaxCols * 4 + 1,
};

static char* g_data;
static size_t g_len;
static int g_truncated;
static size_t* g_starts;
static long g_nrows;
static long g_top;
static int g_rows, g_cols;
static const char* g_name;
static char g_query[kMaxCols];
static char g_message[kMaxCols];
static char g_out[kMaxRows * (kMaxRowBytes + 16) + 256];
static size_t g_out_len;

static void out_put(const char* s, size_t n) {
  memcpy(g_out + g_out_len, s, n);
  g_out_len += n;
}

static void out_str(const char* s) { out_put(s, strlen(s)); }

static void out_flush(void) {
  size_t done = 0;
  while (done < g_out_len) {
    long n = write(1, g_out + done, g_out_len - done);
    if (n <= 0) {
      break;
    }
    done += (size_t)n;
  }
  g_out_len = 0;
}

static int load(int fd) {
  size_t cap = 0;
  for (;;) {
    if (g_len == cap) {
      cap = cap ? cap * 2 : 65536;
      char* grown = realloc(g_data, cap);
      if (grown == NULL) {
        return -1;
      }
      g_data = grown;
    }
    long n = read(fd, g_data + g_len, cap - g_len);
    if (n < 0) {
      return -1;
    }
    if (n == 0) {
      return 0;
    }
    g_len += (size_t)n;
    if (g_len >= kMaxInput) {
      g_truncated = 1;
      return 0;
    }
  }
}

static long g_rows_cap;

static int add_row(size_t start) {
  if (g_nrows + 2 > g_rows_cap) {
    g_rows_cap = g_rows_cap ? g_rows_cap * 2 : 1024;
    size_t* grown = realloc(g_starts, (size_t)g_rows_cap * sizeof(size_t));
    if (grown == NULL) {
      return -1;
    }
    g_starts = grown;
  }
  g_starts[g_nrows++] = start;
  return 0;
}

// 表示行の先頭バイトを g_starts に並べる。1行は表示幅 g_cols-1 桁まで(最終桁への書き込みで画面が動くため)
static int split_rows(void) {
  const int width = g_cols - 1;
  int col = 0;
  if (add_row(0) < 0) {
    return -1;
  }
  g_nrows = g_len > 0;
  for (size_t i = 0; i < g_len;) {
    unsigned cp;
    const int n = utf8_decode((const unsigned char*)g_data + i, (int)(g_len - i), &cp);
    if (cp == '\n') {
      col = 0;
      i += n;
      if (i < g_len && add_row(i) < 0) {
        return -1;
      }
      continue;
    }
    int w = cp == '\t' ? kTabWidth - col % kTabWidth : utf8_cells(cp);
    if (col + w > width) {
      col = 0;
      w = cp == '\t' ? kTabWidth : utf8_cells(cp);
      if (add_row(i) < 0) {
        return -1;
      }
    }
    col += w;
    i += n;
  }
  g_starts[g_nrows] = g_len;
  return 0;
}

// 表示行のUTF-8文字列を作り、バイト数を返す
static int expand_row(long row, char* out) {
  int col = 0;
  int n = 0;
  for (size_t i = g_starts[row]; i < g_starts[row + 1];) {
    unsigned cp;
    i += utf8_decode((const unsigned char*)g_data + i, (int)(g_starts[row + 1] - i), &cp);
    if (cp == '\n' || cp == '\r') {
      continue;
    }
    if (cp == '\t') {
      do {
        out[n++] = ' ';
        ++col;
      } while (col % kTabWidth != 0);
    } else {
      n += utf8_encode(out + n, cp < 0x20 || cp == 0x7f ? '?' : cp);
    }
  }
  out[n] = '\0';
  return n;
}

static long page_rows(void) { return g_rows - 1; }

static long max_top(void) {
  const long m = g_nrows - page_rows();
  return m > 0 ? m : 0;
}

static void draw(void) {
  char line[kMaxRowBytes];
  char pos[24];
  out_str("\x1b[?25l");
  for (long i = 0; i < page_rows(); ++i) {
    snprintf(pos, sizeof(pos), "\x1b[%ld;1H", i + 1);
    out_str(pos);
    if (g_top + i < g_nrows) {
      out_put(line, (size_t)expand_row(g_top + i, line));
    }
    out_str("\x1b[K");
  }
  const long last = g_top + page_rows() < g_nrows ? g_top + page_rows() : g_nrows;
  char status[kMaxRowBytes];
  if (g_message[0] != '\0') {
    snprintf(status, sizeof(status), "%s", g_message);
  } else {
    snprintf(status, sizeof(status), "%s  %ld-%ld/%ld%s  %s", g_name,
             g_nrows ? g_top + 1 : 0, last, g_nrows,
             g_truncated ? " (truncated)" : "",
             last == g_nrows ? "(END)" : "Space:next b:back /:find q:quit");
  }
  const int width = g_cols - 1;
  char fitted[kMaxRowBytes];
  const int cells = utf8_copy_cells(fitted, status, width);
  snprintf(pos, sizeof(pos), "\x1b[%d;1H\x1b[7m", g_rows);
  out_str(pos);
  out_str(fitted);
  for (int i = cells; i < width; ++i) {
    out_str(" ");
  }
  out_str("\x1b[0m");
  out_flush();
}

static unsigned char g_in[64];
static int g_in_len, g_in_pos;

static int in_byte(void) {
  if (g_in_pos == g_in_len) {
    long n = term_read((char*)g_in, sizeof(g_in));
    if (n <= 0) {
      return -1;
    }
    g_in_len = (int)n;
    g_in_pos = 0;
  }
  return g_in[g_in_pos++];
}

static int read_key(void) {
  int c = in_byte();
  if (c >= 0xc0) {
    return utf8_read_rest(c, in_byte);
  }
  if (c >= 0x80) {
    return 0;
  }
  if (c != 0x1b || g_in_pos == g_in_len || g_in[g_in_pos] != '[') {
    return c == 0x1b ? kKeyEsc : c;
  }
  ++g_in_pos;
  int num = -1;
  int modifier = 0;
  for (;;) {
    int d = in_byte();
    if (d == ';') {
      modifier = 1;
    } else if (d >= '0' && d <= '9') {
      if (!modifier) {
        num = (num < 0 ? 0 : num) * 10 + (d - '0');
      }
      continue;
    }
    if (d == ';') {
      continue;
    }
    switch (d) {
      case 'A': return kKeyUp;
      case 'B': return kKeyDown;
      case 'H': return kKeyHome;
      case 'F': return kKeyEnd;
      case '~':
        switch (num) {
          case 1: case 7: return kKeyHome;
          case 4: case 8: return kKeyEnd;
          case 5: return kKeyPageUp;
          case 6: return kKeyPageDown;
        }
        return 0;
      default:
        return 0;
    }
  }
}

static void scroll_to(long top) {
  g_top = top < 0 ? 0 : top > max_top() ? max_top() : top;
}

static int find_next(long from) {
  char line[kMaxRowBytes];
  for (long row = from; row < g_nrows; ++row) {
    expand_row(row, line);
    if (strstr(line, g_query) != NULL) {
      scroll_to(row);
      return 1;
    }
  }
  return 0;
}

static void search(int again) {
  if (!again) {
    size_t len = 0;
    g_query[0] = '\0';
    for (;;) {
      snprintf(g_message, sizeof(g_message), "/%s", g_query);
      draw();
      const int c = read_key();
      if (c < 0 || c == kKeyEsc) {
        g_message[0] = '\0';
        return;
      }
      if (c == '\r' || c == '\n') {
        break;
      }
      if ((c == 0x7f || c == '\b') && len > 0) {
        len = (size_t)utf8_prev((const unsigned char*)g_query, (int)len);
        g_query[len] = '\0';
      } else if (c >= 0x20 && c != 0x7f && c < kKeyUp && len + 4 < sizeof(g_query)) {
        len += (size_t)utf8_encode(g_query + len, (unsigned)c);
        g_query[len] = '\0';
      }
    }
    if (len == 0) {
      g_message[0] = '\0';
      return;
    }
  }
  if (g_query[0] != '\0' && find_next(g_top + 1)) {
    g_message[0] = '\0';
  } else {
    snprintf(g_message, sizeof(g_message), "Pattern not found: %s", g_query);
  }
}

static int run(void) {
  for (;;) {
    draw();
    const int c = read_key();
    g_message[0] = '\0';
    switch (c) {
      case 'q':
      case -1:
        return 0;
      case ' ':
      case 'f':
      case kKeyPageDown:
        scroll_to(g_top + page_rows());
        break;
      case 'b':
      case kKeyPageUp:
        scroll_to(g_top - page_rows());
        break;
      case '\r':
      case '\n':
      case 'j':
      case kKeyDown:
        scroll_to(g_top + 1);
        break;
      case 'k':
      case kKeyUp:
        scroll_to(g_top - 1);
        break;
      case 'g':
      case kKeyHome:
        scroll_to(0);
        break;
      case 'G':
      case kKeyEnd:
        scroll_to(max_top());
        break;
      case '/':
        search(0);
        break;
      case 'n':
        search(1);
        break;
      case 0x0c:
        break;
    }
  }
}

int main(int argc, char** argv) {
  if (argc > 2) {
    printf("usage: more [file]\n");
    return 2;
  }
  int fd = 0;
  g_name = "(stdin)";
  if (argc == 2) {
    fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
      printf("more: cannot open %s\n", argv[1]);
      return 1;
    }
    g_name = argv[1];
  }
  if (load(fd) < 0) {
    printf("more: read error\n");
    return 1;
  }
  const long size = term_size();
  g_rows = (int)(size >> 16) < kMaxRows ? (int)(size >> 16) : kMaxRows;
  g_cols = (int)(size & 0xffff) < kMaxCols ? (int)(size & 0xffff) : kMaxCols;
  if (split_rows() < 0) {
    printf("more: out of memory\n");
    return 1;
  }
  if (term_raw(1) < 0) {
    return 1;
  }
  const int result = run();
  snprintf(g_message, sizeof(g_message), "\x1b[%d;1H\x1b[K\x1b[?25h", g_rows);
  out_str(g_message);
  out_flush();
  return result;
}
