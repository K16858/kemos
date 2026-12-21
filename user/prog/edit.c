#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ulib.h"
#include "utf8.h"

// 行はUTF-8のバイト列。カーソルはコードポイントの境界のバイト位置、画面上の桁は表示幅(全角は2桁)で数える
enum {
  kTabWidth = 8,
  kKeyUp = 0x110000,
  kKeyDown,
  kKeyRight,
  kKeyLeft,
  kKeyHome,
  kKeyEnd,
  kKeyPageUp,
  kKeyPageDown,
  kKeyDelete,
  kKeyEsc,
  kCtrlF = 6,
  kCtrlG = 7,
  kCtrlL = 12,
  kCtrlQ = 17,
  kCtrlS = 19,
  kMaxCols = 256,
  kMaxRows = 64,
  kMaxRowBytes = kMaxCols * 4 + 1,
};

typedef struct {
  char* s;
  int len;
  int cap;
} Line;

static Line* g_lines;
static int g_nlines;
static int g_lines_cap;
static int g_cx, g_cy;
static int g_rowoff, g_coloff;
static int g_rows, g_cols;
static int g_modified;
static const char* g_path;
static char g_msg[kMaxCols];
static char g_query[kMaxCols];
static char g_prompt_text[kMaxCols];
static int g_prompting;
static char g_shadow[kMaxRows][kMaxRowBytes];

static char* g_out;
static size_t g_out_len, g_out_cap;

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

static void out_put(const char* s, size_t n) {
  if (g_out_len + n > g_out_cap) {
    g_out_cap = (g_out_len + n) * 2;
    g_out = realloc(g_out, g_out_cap);
    if (g_out == NULL) {
      _exit(1);
    }
  }
  memcpy(g_out + g_out_len, s, n);
  g_out_len += n;
}

static void out_str(const char* s) { out_put(s, strlen(s)); }

static void die(const char* message) {
  term_raw(0);
  printf("edit: %s\n", message);
  exit(1);
}

static void* xrealloc(void* p, size_t n) {
  p = realloc(p, n);
  if (p == NULL) {
    die("out of memory");
  }
  return p;
}

// cap==0の行はファイル内容の領域を借りている。最初の編集で自前のバッファへ複製する
static void line_reserve(Line* l, int need) {
  if (need + 1 > l->cap) {
    const int cap = (need + 1) * 2;
    char* s = xrealloc(l->cap ? l->s : NULL, (size_t)cap);
    if (l->cap == 0 && l->len > 0) {
      memcpy(s, l->s, (size_t)l->len);
    }
    l->s = s;
    l->cap = cap;
  }
}

static void line_insert(Line* l, int at, const char* s, int n) {
  line_reserve(l, l->len + n);
  memmove(l->s + at + n, l->s + at, (size_t)(l->len - at));
  memcpy(l->s + at, s, (size_t)n);
  l->len += n;
}

static void line_remove(Line* l, int at, int n) {
  memmove(l->s + at, l->s + at + n, (size_t)(l->len - at - n));
  l->len -= n;
}

static void lines_insert(int at) {
  if (g_nlines == g_lines_cap) {
    g_lines_cap = g_lines_cap ? g_lines_cap * 2 : 64;
    g_lines = xrealloc(g_lines, (size_t)g_lines_cap * sizeof(Line));
  }
  memmove(g_lines + at + 1, g_lines + at, (size_t)(g_nlines - at) * sizeof(Line));
  g_lines[at].s = NULL;
  g_lines[at].len = 0;
  g_lines[at].cap = 0;
  ++g_nlines;
}

static void lines_remove(int at) {
  if (g_lines[at].cap > 0) {
    free(g_lines[at].s);
  }
  memmove(g_lines + at, g_lines + at + 1, (size_t)(g_nlines - at - 1) * sizeof(Line));
  --g_nlines;
}

static int load(const char* path) {
  lines_insert(0);
  struct stat st;
  if (stat(path, &st) < 0) {
    if (errno == ENOENT) {
      snprintf(g_msg, sizeof(g_msg), "new file");
      return 0;
    }
    return -1;
  }
  if (S_ISDIR(st.st_mode)) {
    errno = EISDIR;
    return -1;
  }
  char* data = xrealloc(NULL, st.st_size + 1);
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    return -1;
  }
  size_t len = 0;
  long n;
  while (len < st.st_size && (n = read(fd, data + len, st.st_size - len)) > 0) {
    len += (size_t)n;
  }
  close(fd);
  if (len < st.st_size) {
    errno = EIO;
    return -1;
  }
  data[len] = '\0';
  char* p = data;
  const char* end = data + len;
  for (;;) {
    char* nl = memchr(p, '\n', (size_t)(end - p));
    Line* last = &g_lines[g_nlines - 1];
    last->s = p;
    last->len = (int)((nl ? nl : end) - p);
    if (nl == NULL) {
      return 0;
    }
    lines_insert(g_nlines);
    p = nl + 1;
  }
}

static char g_wbuf[8192];
static int g_wlen;

static int write_flush(int fd) {
  int done = 0;
  while (done < g_wlen) {
    long n = write(fd, g_wbuf + done, (size_t)(g_wlen - done));
    if (n <= 0) {
      return -1;
    }
    done += (int)n;
  }
  g_wlen = 0;
  return 0;
}

static int write_put(int fd, const char* s, int n) {
  while (n > 0) {
    int chunk = (int)sizeof(g_wbuf) - g_wlen;
    if (chunk > n) {
      chunk = n;
    }
    memcpy(g_wbuf + g_wlen, s, (size_t)chunk);
    g_wlen += chunk;
    s += chunk;
    n -= chunk;
    if (g_wlen == (int)sizeof(g_wbuf) && write_flush(fd) < 0) {
      return -1;
    }
  }
  return 0;
}

static int save(void) {
  int fd = open(g_path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) {
    snprintf(g_msg, sizeof(g_msg), "cannot write %s: %s", g_path, strerror(errno));
    return -1;
  }
  long total = 0;
  int failed = 0;
  g_wlen = 0;
  for (int i = 0; i < g_nlines && !failed; ++i) {
    failed = write_put(fd, g_lines[i].s, g_lines[i].len) < 0;
    total += g_lines[i].len;
    if (i + 1 < g_nlines) {
      failed = failed || write_put(fd, "\n", 1) < 0;
      ++total;
    }
  }
  failed = failed || write_flush(fd) < 0;
  close(fd);
  if (failed) {
    snprintf(g_msg, sizeof(g_msg), "write error: %s", strerror(errno));
    return -1;
  }
  g_modified = 0;
  snprintf(g_msg, sizeof(g_msg), "%ld bytes written", total);
  return 0;
}

static int char_len(const Line* l, int at) {
  unsigned cp;
  return at < l->len ? utf8_decode((const unsigned char*)l->s + at, l->len - at, &cp) : 1;
}

static int render_col(const Line* l, int cx) {
  int col = 0;
  for (int i = 0; i < cx;) {
    unsigned cp;
    i += utf8_decode((const unsigned char*)l->s + i, l->len - i, &cp);
    col += cp == '\t' ? kTabWidth - col % kTabWidth : utf8_cells(cp);
  }
  return col;
}

// 表示桁rx以下で最も右の文字境界のバイト位置
static int col_to_index(const Line* l, int rx) {
  int col = 0;
  int i = 0;
  while (i < l->len) {
    unsigned cp;
    const int n = utf8_decode((const unsigned char*)l->s + i, l->len - i, &cp);
    col += cp == '\t' ? kTabWidth - col % kTabWidth : utf8_cells(cp);
    if (col > rx) {
      break;
    }
    i += n;
  }
  return i;
}

static int str_cells(const char* s) {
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
static int copy_cells(char* dst, const char* src, int max_cells) {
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

static int put_utf8(char* dst, unsigned cp) {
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

// 画面1行ぶんの文字列を作り、使った表示幅を返す。左端(g_coloff)や右端で全角が切れる所は空白にする
static int format_row(int filerow, char* dst) {
  int n = 0;
  int cells = 0;
  if (filerow < g_nlines) {
    const Line* l = &g_lines[filerow];
    int col = 0;
    for (int i = 0; i < l->len && col < g_coloff + g_cols;) {
      unsigned cp;
      i += utf8_decode((const unsigned char*)l->s + i, l->len - i, &cp);
      const int w = cp == '\t' ? kTabWidth - col % kTabWidth : utf8_cells(cp);
      if (col + w > g_coloff + g_cols) {
        break;
      }
      if (cp == '\t' || col < g_coloff) {
        for (int k = col < g_coloff ? g_coloff : col; k < col + w; ++k) {
          dst[n++] = ' ';
          ++cells;
        }
      } else {
        n += put_utf8(dst + n, cp < 0x20 || cp == 0x7f ? '?' : cp);
        cells += w;
      }
      col += w;
    }
  }
  dst[n] = '\0';
  return cells;
}

static void scroll(int rx) {
  const int text_rows = g_rows - 2;
  if (g_cy < g_rowoff) {
    g_rowoff = g_cy;
  }
  if (g_cy >= g_rowoff + text_rows) {
    g_rowoff = g_cy - text_rows + 1;
  }
  if (rx < g_coloff) {
    g_coloff = rx;
  }
  if (rx >= g_coloff + g_cols) {
    g_coloff = rx - g_cols + 1;
  }
}

static void put_row(int row, const char* text, int cells, int reverse) {
  if (strcmp(g_shadow[row], text) == 0) {
    return;
  }
  strcpy(g_shadow[row], text);
  char pos[16];
  snprintf(pos, sizeof(pos), "\x1b[%d;1H", row + 1);
  out_str(pos);
  if (reverse) {
    out_str("\x1b[7m");
  }
  out_str(text);
  if (reverse) {
    out_str("\x1b[0m");
  } else if (cells < g_cols) {
    out_str("\x1b[K");
  }
}

static void render(void) {
  const int rx = g_cy < g_nlines ? render_col(&g_lines[g_cy], g_cx) : 0;
  scroll(rx);
  out_str("\x1b[?25l");
  char text[kMaxRowBytes];
  for (int row = 0; row < g_rows - 2; ++row) {
    const int cells = format_row(g_rowoff + row, text);
    put_row(row, text, cells, 0);
  }
  char left[kMaxCols];
  char right[64];
  snprintf(left, sizeof(left), " %s%s", g_path, g_modified ? " [modified]" : "");
  snprintf(right, sizeof(right), "Ln %d/%d Col %d ", g_cy + 1, g_nlines, rx + 1);
  const int width = g_cols - 1;
  const int rlen = (int)strlen(right);
  const int lcells = copy_cells(text, left, width);
  int n = (int)strlen(text);
  const int right_at = width - rlen > lcells ? width - rlen : width;
  memset(text + n, ' ', (size_t)(right_at - lcells));
  n += right_at - lcells;
  if (right_at < width) {
    memcpy(text + n, right, (size_t)rlen);
    n += rlen;
  }
  text[n] = '\0';
  put_row(g_rows - 2, text, width, 1);
  const int mcells = copy_cells(text, g_prompting ? g_prompt_text : g_msg, g_cols - 1);
  put_row(g_rows - 1, text, mcells, 0);
  char pos[32];
  if (g_prompting) {
    snprintf(pos, sizeof(pos), "\x1b[%d;%dH", g_rows, mcells + 1);
  } else {
    snprintf(pos, sizeof(pos), "\x1b[%d;%dH", g_cy - g_rowoff + 1, rx - g_coloff + 1);
  }
  out_str(pos);
  out_str("\x1b[?25h");
  out_flush();
}

static void redraw_all(void) {
  memset(g_shadow, 0xff, sizeof(g_shadow));
  out_str("\x1b[2J");
}

static unsigned char g_in[256];
static int g_in_len, g_in_pos;

static int in_byte(void) {
  if (g_in_pos == g_in_len) {
    long n = read(0, g_in, sizeof(g_in));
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
    unsigned char bytes[4] = {(unsigned char)c};
    const int total = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
    for (int i = 1; i < total; ++i) {
      const int next = in_byte();
      if (next < 0) {
        return -1;
      }
      bytes[i] = (unsigned char)next;
    }
    unsigned cp;
    return utf8_decode(bytes, total, &cp) == total ? (int)cp : 0;
  }
  if (c >= 0x80) {
    return 0;
  }
  if (c != 0x1b || g_in_pos == g_in_len || g_in[g_in_pos] != '[') {
    return c == 0x1b ? kKeyEsc : c;
  }
  ++g_in_pos;
  int num = 0;
  for (;;) {
    int d = in_byte();
    if (d >= '0' && d <= '9') {
      num = num * 10 + (d - '0');
      continue;
    }
    switch (d) {
      case 'A': return kKeyUp;
      case 'B': return kKeyDown;
      case 'C': return kKeyRight;
      case 'D': return kKeyLeft;
      case 'H': return kKeyHome;
      case 'F': return kKeyEnd;
      case '~':
        switch (num) {
          case 1: case 7: return kKeyHome;
          case 4: case 8: return kKeyEnd;
          case 3: return kKeyDelete;
          case 5: return kKeyPageUp;
          case 6: return kKeyPageDown;
        }
        return 0;
      default:
        return 0;
    }
  }
}

// message行で1行入力する。Escで取り消し(0)、Enterで確定(1)
static int prompt(const char* label, char* buf, int cap) {
  int len = 0;
  buf[0] = '\0';
  g_prompting = 1;
  int result = 0;
  for (;;) {
    snprintf(g_prompt_text, sizeof(g_prompt_text), "%s%s", label, buf);
    render();
    int c = read_key();
    if (c < 0 || c == kKeyEsc) {
      break;
    }
    if (c == '\r' || c == '\n') {
      result = 1;
      break;
    }
    if ((c == 0x7f || c == 8) && len > 0) {
      len = utf8_prev((const unsigned char*)buf, len);
      buf[len] = '\0';
    } else if (c >= 0x20 && c != 0x7f && c < kKeyUp && len + 4 < cap &&
               str_cells(label) + str_cells(buf) + 3 < g_cols) {
      len += put_utf8(buf + len, (unsigned)c);
      buf[len] = '\0';
    }
  }
  g_prompting = 0;
  g_msg[0] = '\0';
  return result;
}

static void insert_char(unsigned cp) {
  char bytes[4];
  const int n = put_utf8(bytes, cp);
  line_insert(&g_lines[g_cy], g_cx, bytes, n);
  g_cx += n;
  g_modified = 1;
}

static void insert_newline(void) {
  lines_insert(g_cy + 1);
  Line* l = &g_lines[g_cy];
  line_insert(&g_lines[g_cy + 1], 0, l->s + g_cx, l->len - g_cx);
  l->len = g_cx;
  ++g_cy;
  g_cx = 0;
  g_modified = 1;
}

static void delete_back(void) {
  if (g_cx > 0) {
    const int prev = utf8_prev((const unsigned char*)g_lines[g_cy].s, g_cx);
    line_remove(&g_lines[g_cy], prev, g_cx - prev);
    g_cx = prev;
  } else if (g_cy > 0) {
    Line* prev = &g_lines[g_cy - 1];
    g_cx = prev->len;
    line_insert(prev, prev->len, g_lines[g_cy].s, g_lines[g_cy].len);
    lines_remove(g_cy);
    --g_cy;
  } else {
    return;
  }
  g_modified = 1;
}

static void delete_forward(void) {
  Line* l = &g_lines[g_cy];
  if (g_cx < l->len) {
    line_remove(l, g_cx, char_len(l, g_cx));
  } else if (g_cy + 1 < g_nlines) {
    line_insert(l, l->len, g_lines[g_cy + 1].s, g_lines[g_cy + 1].len);
    lines_remove(g_cy + 1);
  } else {
    return;
  }
  g_modified = 1;
}

static void move_key(int key) {
  const int rx = render_col(&g_lines[g_cy], g_cx);
  int vertical = 0;
  switch (key) {
    case kKeyLeft:
      if (g_cx > 0) {
        g_cx = utf8_prev((const unsigned char*)g_lines[g_cy].s, g_cx);
      } else if (g_cy > 0) {
        --g_cy;
        g_cx = g_lines[g_cy].len;
      }
      break;
    case kKeyRight:
      if (g_cx < g_lines[g_cy].len) {
        g_cx += char_len(&g_lines[g_cy], g_cx);
      } else if (g_cy + 1 < g_nlines) {
        ++g_cy;
        g_cx = 0;
      }
      break;
    case kKeyUp:
      vertical = 1;
      if (g_cy > 0) {
        --g_cy;
      }
      break;
    case kKeyDown:
      vertical = 1;
      if (g_cy + 1 < g_nlines) {
        ++g_cy;
      }
      break;
    case kKeyHome:
      g_cx = 0;
      break;
    case kKeyEnd:
      g_cx = g_lines[g_cy].len;
      break;
    case kKeyPageUp:
      vertical = 1;
      g_cy = g_cy > g_rows - 2 ? g_cy - (g_rows - 2) : 0;
      break;
    case kKeyPageDown:
      vertical = 1;
      g_cy = g_cy + (g_rows - 2) < g_nlines ? g_cy + (g_rows - 2) : g_nlines - 1;
      break;
  }
  if (vertical) {
    g_cx = col_to_index(&g_lines[g_cy], rx);
  }
}

static void find(void) {
  char buf[kMaxCols];
  if (!prompt("Find: ", buf, sizeof(buf))) {
    return;
  }
  if (buf[0] != '\0') {
    strcpy(g_query, buf);
  }
  if (g_query[0] == '\0') {
    return;
  }
  for (int i = 0; i <= g_nlines; ++i) {
    const int row = (g_cy + i) % g_nlines;
    const Line* l = &g_lines[row];
    const int from = i == 0 ? g_cx + char_len(l, g_cx) : 0;
    if (from > l->len || l->len == 0) {
      continue;
    }
    l->s[l->len] = '\0';
    const char* hit = strstr(l->s + from, g_query);
    if (hit != NULL) {
      g_cy = row;
      g_cx = (int)(hit - l->s);
      return;
    }
  }
  snprintf(g_msg, sizeof(g_msg), "not found: %s", g_query);
}

static void goto_line(void) {
  char buf[32];
  if (!prompt("Goto line: ", buf, sizeof(buf))) {
    return;
  }
  char* end;
  long n = strtol(buf, &end, 10);
  if (buf[0] == '\0' || *end != '\0' || n < 1) {
    snprintf(g_msg, sizeof(g_msg), "invalid line number");
    return;
  }
  g_cy = n > g_nlines ? g_nlines - 1 : (int)n - 1;
  g_cx = 0;
}

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: edit <path>\n");
    return 2;
  }
  g_path = argv[1];
  long size = term_size();
  g_rows = (int)(size >> 16);
  g_cols = (int)(size & 0xffff);
  if (g_rows < 4 || g_rows > kMaxRows || g_cols < 20 || g_cols > kMaxCols) {
    printf("edit: unsupported terminal size %dx%d\n", g_cols, g_rows);
    return 1;
  }
  if (load(g_path) < 0) {
    printf("edit: cannot read %s: %s\n", g_path, strerror(errno));
    return 1;
  }
  if (g_msg[0] == '\0') {
    snprintf(g_msg, sizeof(g_msg), "Ctrl+S save  Ctrl+Q quit  Ctrl+F find  Ctrl+G goto");
  }
  term_raw(1);
  redraw_all();
  int quit_armed = 0;
  for (;;) {
    render();
    int key = read_key();
    if (key < 0) {
      break;
    }
    const int armed = quit_armed;
    quit_armed = 0;
    switch (key) {
      case kCtrlQ:
        if (!g_modified || armed) {
          out_str("\x1b[2J\x1b[H");
          out_flush();
          term_raw(0);
          return 0;
        }
        snprintf(g_msg, sizeof(g_msg), "unsaved changes: press Ctrl+Q again to quit");
        quit_armed = 1;
        break;
      case kCtrlS:
        save();
        break;
      case kCtrlF:
        find();
        break;
      case kCtrlG:
        goto_line();
        break;
      case kCtrlL:
        redraw_all();
        break;
      case '\r':
      case '\n':
        insert_newline();
        break;
      case 0x7f:
      case 8:
        delete_back();
        break;
      case kKeyDelete:
        delete_forward();
        break;
      case kKeyUp: case kKeyDown: case kKeyLeft: case kKeyRight:
      case kKeyHome: case kKeyEnd: case kKeyPageUp: case kKeyPageDown:
        move_key(key);
        break;
      default:
        if (key == '\t' || (key >= 0x20 && key != 0x7f && key < kKeyUp)) {
          insert_char((unsigned)key);
        }
        break;
    }
  }
  term_raw(0);
  return 1;
}
