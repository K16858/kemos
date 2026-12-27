#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"
#include "utf8.h"

enum {
  kLineMax = 4096,
  kHistoryMax = 64,
  kHistoryLine = 512,
  kPathMax = 256,
  kNameMax = 256,
  kMaxStages = 4,
  kMaxArgs = 16,
  kMaxCandidates = 64,
  kShiftModifier = 2,
  kOutMax = 8192,
};

static char g_out[kOutMax];
static size_t g_out_len;

static void out_flush(void) {
  size_t done = 0;
  while (done < g_out_len) {
    const long n = write(1, g_out + done, g_out_len - done);
    if (n <= 0) {
      break;
    }
    done += (size_t)n;
  }
  g_out_len = 0;
}

static void out_put(const char* s, size_t n) {
  while (n > 0) {
    if (g_out_len == kOutMax) {
      out_flush();
    }
    size_t part = kOutMax - g_out_len;
    if (part > n) {
      part = n;
    }
    memcpy(g_out + g_out_len, s, part);
    g_out_len += part;
    s += part;
    n -= part;
  }
}

static void out_str(const char* s) { out_put(s, strlen(s)); }

static void out_repeat(const char* unit, size_t unit_len, size_t times) {
  while (times-- > 0) {
    out_put(unit, unit_len);
  }
}

static void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

static void say(const char* fmt, ...) {
  char text[512];
  __builtin_va_list args;
  __builtin_va_start(args, fmt);
  const int n = vsnprintf(text, sizeof(text), fmt, args);
  __builtin_va_end(args);
  out_put(text, (size_t)(n < (int)sizeof(text) ? n : (int)sizeof(text) - 1));
  out_flush();
}

static char g_buf[kLineMax];
static size_t g_len;
static size_t g_cursor;
static int g_too_long;
static int g_done;

enum { kEscNone, kEscEsc, kEscCsi };
static int g_escape;
static unsigned g_param;
static unsigned g_prev_param;
static int g_has_modifier;

static unsigned char g_utf8[4];
static size_t g_utf8_len;
static size_t g_utf8_total;

static char g_history[kHistoryMax][kHistoryLine];
static size_t g_history_count;
static size_t g_history_pos;
static char g_saved[kLineMax];

static size_t prev_start(size_t pos) {
  do {
    --pos;
  } while (pos > 0 && ((unsigned char)g_buf[pos] & 0xc0) == 0x80);
  return pos;
}

static size_t char_length(size_t pos) {
  unsigned cp;
  return (size_t)utf8_decode((const unsigned char*)g_buf + pos,
                             (int)(g_len - pos), &cp);
}

static size_t measure_cells(size_t from, size_t to, size_t* chars) {
  size_t cells = 0;
  size_t count = 0;
  while (from < to) {
    unsigned cp;
    from += (size_t)utf8_decode((const unsigned char*)g_buf + from,
                                (int)(g_len - from), &cp);
    cells += (size_t)utf8_cells(cp);
    ++count;
  }
  if (chars != NULL) {
    *chars = count;
  }
  return cells;
}

static void move_left(size_t n) { out_repeat("\x1b[D", 3, n); }

static void move_right(size_t n) { out_repeat("\x1b[C", 3, n); }

static void move_to(size_t pos) {
  if (pos < g_cursor) {
    move_left(measure_cells(pos, g_cursor, NULL));
  } else {
    move_right(measure_cells(g_cursor, pos, NULL));
  }
  g_cursor = pos;
}

static void insert(const char* text, size_t n) {
  if (g_len + n >= kLineMax) {
    g_too_long = 1;
    return;
  }
  memmove(g_buf + g_cursor + n, g_buf + g_cursor, g_len - g_cursor + 1);
  memcpy(g_buf + g_cursor, text, n);
  g_len += n;
  g_cursor += n;
  out_put(g_buf + g_cursor - n, g_len - g_cursor + n);
  move_left(measure_cells(g_cursor, g_len, NULL));
}

static void erase_range(size_t from, size_t to) {
  move_to(to);
  size_t chars;
  const size_t cells = measure_cells(from, to, &chars);
  out_repeat("\b", 1, chars);
  g_cursor = from;
  memmove(g_buf + from, g_buf + to, g_len - to + 1);
  g_len -= to - from;
  out_put(g_buf + from, g_len - from);
  out_repeat(" ", 1, cells);
  move_left(measure_cells(from, g_len, NULL) + cells);
}

static void replace_line(const char* text) {
  move_to(g_len);
  size_t chars;
  measure_cells(0, g_len, &chars);
  out_repeat("\b", 1, chars);
  g_len = 0;
  g_cursor = 0;
  g_buf[0] = '\0';
  insert(text, strlen(text));
}

static void recall(int older) {
  if (older ? g_history_pos == 0 : g_history_pos >= g_history_count) {
    return;
  }
  if (g_history_pos == g_history_count) {
    memcpy(g_saved, g_buf, g_len + 1);
  }
  g_history_pos = older ? g_history_pos - 1 : g_history_pos + 1;
  replace_line(g_history_pos == g_history_count ? g_saved
                                                : g_history[g_history_pos]);
}

static void navigate(char final, unsigned param, unsigned modifier) {
  if (final == '~' && modifier == kShiftModifier && (param == 5 || param == 6)) {
    const int page = (int)(term_size() >> 16) - 1;
    term_scroll(param == 5 ? page : -page);
    return;
  }
  term_scroll(0);
  switch (final) {
    case 'A':
      recall(1);
      break;
    case 'B':
      recall(0);
      break;
    case 'C':
      if (g_cursor < g_len) {
        move_to(g_cursor + char_length(g_cursor));
      }
      break;
    case 'D':
      if (g_cursor > 0) {
        move_to(prev_start(g_cursor));
      }
      break;
    case 'H':
      move_to(0);
      break;
    case 'F':
      move_to(g_len);
      break;
    case '~':
      if (param == 1 || param == 7) {
        move_to(0);
      } else if (param == 4 || param == 8) {
        move_to(g_len);
      } else if (param == 3 && g_cursor < g_len) {
        erase_range(g_cursor, g_cursor + char_length(g_cursor));
      }
      break;
  }
}

static void push_escape(char c) {
  if (g_escape == kEscEsc) {
    g_escape = (c == '[' || c == 'O') ? kEscCsi : kEscNone;
    g_param = 0;
    g_prev_param = 0;
    g_has_modifier = 0;
  } else if (c >= '0' && c <= '9') {
    g_param = g_param * 10 + (unsigned)(c - '0');
  } else if (c == ';') {
    g_prev_param = g_param;
    g_param = 0;
    g_has_modifier = 1;
  } else {
    g_escape = kEscNone;
    if (g_has_modifier) {
      navigate(c, g_prev_param, g_param);
    } else {
      navigate(c, g_param, 0);
    }
  }
}

// 0x80以上のバイトを1文字分ためて挿入する。ためている間や不正な並びは1を返して捨てる
static int push_utf8(char c) {
  const unsigned char byte = (unsigned char)c;
  if (byte < 0x80) {
    g_utf8_len = 0;
    return 0;
  }
  if (byte >= 0xc0) {
    g_utf8_len = 0;
    g_utf8_total = byte >= 0xf0 ? 4 : byte >= 0xe0 ? 3 : 2;
  } else if (g_utf8_len == 0) {
    return 1;
  }
  g_utf8[g_utf8_len++] = byte;
  if (g_utf8_len == g_utf8_total) {
    g_utf8_len = 0;
    unsigned cp;
    if ((size_t)utf8_decode(g_utf8, (int)g_utf8_total, &cp) == g_utf8_total) {
      insert((const char*)g_utf8, g_utf8_total);
    }
  }
  return 1;
}

static void print_prompt(void) {
  char cwd[kPathMax];
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    strcpy(cwd, "?");
  }
  out_str(cwd);
  out_str("> ");
  out_flush();
}

static char g_candidates[kMaxCandidates][kNameMax + 2];
static size_t g_candidate_count;
static int g_more_candidates;

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

static int has_prefix(const char* name, const char* prefix, size_t n) {
  if (strlen(name) < n) {
    return 0;
  }
  for (size_t i = 0; i < n; ++i) {
    if (lower(name[i]) != lower(prefix[i])) {
      return 0;
    }
  }
  return 1;
}

static void add_candidate(const char* name, int dir) {
  const size_t n = strlen(name);
  if (n + 2 > sizeof(g_candidates[0]) || strchr(name, ' ') != NULL) {
    return;
  }
  for (size_t i = 0; i < g_candidate_count; ++i) {
    if (strncmp(g_candidates[i], name, n) == 0 &&
        (g_candidates[i][n] == '\0' || (dir && g_candidates[i][n] == '/' &&
                                        g_candidates[i][n + 1] == '\0'))) {
      return;
    }
  }
  if (g_candidate_count == kMaxCandidates) {
    g_more_candidates = 1;
    return;
  }
  memcpy(g_candidates[g_candidate_count], name, n);
  g_candidates[g_candidate_count][n] = dir ? '/' : '\0';
  g_candidates[g_candidate_count][n + (dir ? 1 : 0)] = '\0';
  ++g_candidate_count;
}

static char** g_commands;
static size_t g_command_count;

static int load_commands(void) {
  char name[kNameMax];
  for (unsigned long i = 0;; ++i) {
    if (names(NAMES_COMMANDS, i, name, sizeof(name)) < 0) {
      return 0;
    }
    char** grown = realloc(g_commands, (g_command_count + 1) * sizeof(char*));
    if (grown == NULL) {
      return -1;
    }
    g_commands = grown;
    g_commands[g_command_count] = strdup(name);
    if (g_commands[g_command_count++] == NULL) {
      return -1;
    }
  }
}

static int is_command(const char* name) {
  for (size_t i = 0; i < g_command_count; ++i) {
    if (strcmp(g_commands[i], name) == 0) {
      return 1;
    }
  }
  return 0;
}

static void collect_directory(const char* dir, const char* prefix, size_t n,
                              int directories_only_marked) {
  size_t count;
  struct UserDirent* entries = read_dir_all(dir, &count);
  if (entries == NULL) {
    return;
  }
  for (size_t i = 0; i < count; ++i) {
    if (strcmp(entries[i].name, ".") != 0 && strcmp(entries[i].name, "..") != 0 &&
        has_prefix(entries[i].name, prefix, n)) {
      add_candidate(entries[i].name, directories_only_marked && entries[i].is_dir);
    }
  }
  free(entries);
}

static void collect_commands(const char* prefix, size_t n) {
  for (size_t i = 0; i < g_command_count; ++i) {
    if (has_prefix(g_commands[i], prefix, n)) {
      add_candidate(g_commands[i], 0);
    }
  }
  char name[kNameMax];
  for (unsigned long i = 0; names(NAMES_PROGRAMS, i, name, sizeof(name)) >= 0; ++i) {
    if (has_prefix(name, prefix, n)) {
      add_candidate(name, 0);
    }
  }
  collect_directory("/bin", prefix, n, 0);
}

// 補完する単語の最後の要素の長さを返す
static size_t collect_paths(const char* word, size_t length) {
  const char* base = word;
  for (const char* c = word; c < word + length; ++c) {
    if (*c == '/') {
      base = c + 1;
    }
  }
  char dir[kPathMax];
  const size_t dir_len = (size_t)(base - word);
  const size_t base_len = length - dir_len;
  if (dir_len >= sizeof(dir)) {
    return base_len;
  }
  if (dir_len == 0) {
    strcpy(dir, ".");
  } else {
    memcpy(dir, word, dir_len);
    dir[dir_len] = '\0';
  }
  collect_directory(dir, base, base_len, 1);
  return base_len;
}

static size_t common_prefix(void) {
  size_t n = strlen(g_candidates[0]);
  for (size_t i = 1; i < g_candidate_count; ++i) {
    size_t k = 0;
    while (k < n && lower(g_candidates[0][k]) == lower(g_candidates[i][k])) {
      ++k;
    }
    n = k;
  }
  return n;
}

static void complete_tab(void) {
  size_t start = g_cursor;
  while (start > 0 && g_buf[start - 1] != ' ') {
    --start;
  }
  size_t length = g_cursor - start;
  size_t lead = 0;
  while (lead < start && g_buf[lead] == ' ') {
    ++lead;
  }

  g_candidate_count = 0;
  g_more_candidates = 0;
  if (lead == start) {
    collect_commands(g_buf + start, length);
  } else {
    length = collect_paths(g_buf + start, length);
  }
  if (g_candidate_count == 0) {
    return;
  }

  const size_t common = common_prefix();
  if (common > length) {
    char text[sizeof(g_candidates[0]) + 1];
    memcpy(text, g_candidates[0] + length, common - length);
    text[common - length] = '\0';
    if (g_candidate_count == 1 && text[common - length - 1] != '/') {
      text[common - length] = ' ';
      text[common - length + 1] = '\0';
    }
    insert(text, strlen(text));
    return;
  }
  if (g_candidate_count == 1) {
    if (g_candidates[0][common - 1] != '/') {
      insert(" ", 1);
    }
    return;
  }
  out_str("\n");
  for (size_t i = 0; i < g_candidate_count; ++i) {
    out_str(g_candidates[i]);
    out_str("  ");
  }
  out_str(g_more_candidates ? "...\n" : "\n");
  print_prompt();
  out_put(g_buf, g_len);
  move_left(measure_cells(g_cursor, g_len, NULL));
}

static void push_char(char c) {
  if (g_escape != kEscNone) {
    push_escape(c);
    return;
  }
  if (c != '\x1b') {
    term_scroll(0);
  }
  if (push_utf8(c)) {
    return;
  }
  switch (c) {
    case '\x1b':
      g_escape = kEscEsc;
      break;
    case '\r':
    case '\n':
      out_str("\n");
      g_done = 1;
      break;
    case '\b':
    case 0x7f:
      if (g_cursor > 0) {
        erase_range(prev_start(g_cursor), g_cursor);
      }
      break;
    case '\t':
      complete_tab();
      break;
    case '\x01':
      move_to(0);
      break;
    case '\x05':
      move_to(g_len);
      break;
    case '\x15':
      erase_range(0, g_cursor);
      break;
    default:
      if (c >= 0x20 && c < 0x7f) {
        insert(&c, 1);
      }
      break;
  }
}

static void reload_history(void) {
  g_history_count = 0;
  while (g_history_count < kHistoryMax &&
         names(NAMES_HISTORY, g_history_count, g_history[g_history_count],
               kHistoryLine) >= 0) {
    ++g_history_count;
  }
  g_history_pos = g_history_count;
}

// 1行を編集して g_buf へ入れる。Enterで1を返し、読めなければ0
static int read_line(void) {
  g_len = 0;
  g_cursor = 0;
  g_buf[0] = '\0';
  g_too_long = 0;
  g_done = 0;
  g_escape = kEscNone;
  g_utf8_len = 0;
  while (!g_done) {
    char data[128];
    const long n = term_read(data, sizeof(data));
    if (n <= 0) {
      return 0;
    }
    for (long i = 0; i < n && !g_done; ++i) {
      push_char(data[i]);
    }
    out_flush();
  }
  return 1;
}

typedef struct {
  char* text[kMaxStages];
  int count;
  char in[kPathMax];
  char out[kPathMax];
  int has_in;
  int has_out;
  int append;
} Pipeline;

static int is_escape(const char* p) {
  return p[0] == '\\' && (p[1] == '"' || p[1] == '\\');
}

static void trim_end(char* text) {
  size_t n = strlen(text);
  while (n > 0 && text[n - 1] == ' ') {
    text[--n] = '\0';
  }
}

// pのリダイレクト先をdstへ読む。単語の終わりを返し、失敗はNULLで*errorに理由
static char* read_target(char* p, char* dst, const char** error) {
  size_t n = 0;
  int quoted = 0;
  while (*p != '\0' && (quoted || (*p != ' ' && *p != '|' && *p != '<' && *p != '>'))) {
    if (*p == '"') {
      quoted = !quoted;
      ++p;
      continue;
    }
    if (is_escape(p)) {
      ++p;
    }
    if (n + 1 >= kPathMax) {
      *error = "redirection path too long";
      return NULL;
    }
    dst[n++] = *p++;
  }
  dst[n] = '\0';
  if (quoted) {
    *error = "unterminated quote";
  } else if (n == 0) {
    *error = "missing file name after redirection";
  }
  return *error == NULL ? p : NULL;
}

// 引用符の外の '|' で行を分け、"< file" "> file" ">> file" を取り除く。成功はNULL、失敗は理由
static const char* parse_pipeline(char* line, Pipeline* pl) {
  pl->count = 0;
  pl->has_in = 0;
  pl->has_out = 0;
  pl->append = 0;
  int out_stage = 0;
  char* stage = line;
  int quoted = 0;
  for (char* p = line;;) {
    const char c = *p;
    if (c == '"') {
      quoted = !quoted;
      ++p;
    } else if (is_escape(p)) {
      p += 2;
    } else if (c == '\0' || (!quoted && c == '|')) {
      if (pl->count == kMaxStages) {
        return "too many pipeline stages";
      }
      while (*stage == ' ') {
        ++stage;
      }
      pl->text[pl->count++] = stage;
      if (c == '\0') {
        break;
      }
      *p++ = '\0';
      stage = p;
    } else if (!quoted && (c == '<' || c == '>')) {
      char* start = p++;
      const int input = c == '<';
      const int append = !input && *p == '>';
      p += append;
      while (*p == ' ') {
        ++p;
      }
      if (input ? pl->has_in : pl->has_out) {
        return "duplicate redirection";
      }
      if (input && pl->count != 0) {
        return "input can only be redirected on the first command";
      }
      const char* error = NULL;
      p = read_target(p, input ? pl->in : pl->out, &error);
      if (p == NULL) {
        return error;
      }
      if (input) {
        pl->has_in = 1;
      } else {
        pl->has_out = 1;
        pl->append = append;
        out_stage = pl->count;
      }
      memset(start, ' ', (size_t)(p - start));
    } else {
      ++p;
    }
  }
  for (int i = 0; i < pl->count; ++i) {
    trim_end(pl->text[i]);
  }
  if (pl->has_out && out_stage != pl->count - 1) {
    return "output can only be redirected on the last command";
  }
  if (pl->count > 1 || pl->has_in || pl->has_out) {
    for (int i = 0; i < pl->count; ++i) {
      if (pl->text[i][0] == '\0') {
        return "empty command";
      }
    }
  }
  return NULL;
}

// textを書き換えながら単語に分ける。"..." でまとめ、\" と \\ はエスケープ。成功はNULL、失敗は理由
static const char* split_words(char* text, char** argv, int* argc) {
  *argc = 0;
  char* r = text;
  for (;;) {
    while (*r == ' ') {
      ++r;
    }
    if (*r == '\0') {
      argv[*argc] = NULL;
      return NULL;
    }
    if (*argc == kMaxArgs) {
      return "too many arguments";
    }
    char* w = r;
    argv[(*argc)++] = w;
    int quoted = 0;
    while (*r != '\0' && (quoted || *r != ' ')) {
      if (*r == '"') {
        quoted = !quoted;
        ++r;
      } else {
        if (is_escape(r)) {
          ++r;
        }
        *w++ = *r++;
      }
    }
    if (quoted) {
      return "unterminated quote";
    }
    if (*r != '\0') {
      ++r;
    }
    *w = '\0';
  }
}

static void close_fd(int fd) {
  if (fd >= 0) {
    close(fd);
  }
}

static int is_run_prefix(const char* text) {
  return strncmp(text, "run", 3) == 0 && (text[3] == ' ' || text[3] == '\0');
}

static char* first_word(const char* text, char* name, size_t cap) {
  size_t n = 0;
  while (text[n] != '\0' && text[n] != ' ' && n + 1 < cap) {
    name[n] = text[n];
    ++n;
  }
  name[n] = '\0';
  return name;
}

static int run_pipeline(Pipeline* pl, int builtin_first) {
  const int n = pl->count;
  const int first = builtin_first;
  char* argv[kMaxStages][kMaxArgs + 1];
  int background = 0;

  if (builtin_first && pl->has_in) {
    say("a built-in command has no input to redirect\n");
    return 1;
  }
  for (int i = first; i < n; ++i) {
    char* text = pl->text[i];
    if (is_run_prefix(text)) {
      text += text[3] == ' ' ? 4 : 3;
    }
    int argc;
    const char* error = split_words(text, argv[i], &argc);
    if (error != NULL) {
      say("%s\n", error);
      return 1;
    }
    if (argc > 0 && strcmp(argv[i][0], "-b") == 0) {
      if (n != 1) {
        say("-b cannot be used with a pipe or redirection\n");
        return 1;
      }
      background = 1;
      memmove(argv[i], argv[i] + 1, (size_t)argc * sizeof(char*));
      --argc;
    }
    if (argc == 0) {
      say("missing program name\n");
      return 1;
    }
  }

  int prev_in = -1;
  int final_out = -1;
  if (pl->has_in) {
    prev_in = open(pl->in, O_RDONLY);
    if (prev_in < 0) {
      say("%s: %s\n", pl->in, strerror(errno));
      return 1;
    }
  }
  if (pl->has_out) {
    final_out = open(pl->out, O_WRONLY | O_CREAT | (pl->append ? O_APPEND : O_TRUNC));
    if (final_out < 0) {
      say("%s: %s\n", pl->out, strerror(errno));
      close_fd(prev_in);
      return 1;
    }
  }

  long pids[kMaxStages];
  int spawned = 0;
  int builtin_out = -1;
  int failed = 0;
  for (int i = 0; i < n && !failed; ++i) {
    const int in = prev_in;
    prev_in = -1;
    int out;
    if (i < n - 1) {
      int fds[2];
      if (pipe_open(fds) < 0) {
        say("cannot create a pipe\n");
        close_fd(in);
        failed = 1;
        break;
      }
      prev_in = fds[0];
      out = fds[1];
    } else {
      out = final_out;
      final_out = -1;
    }
    if (i < first) {
      builtin_out = out;
      continue;
    }
    const long pid = spawnx((const char* const*)argv[i], in, out,
                            background ? SPAWN_BACKGROUND : 0);
    if (pid < 0) {
      say("%s: %s\n", argv[i][0], pid == -ENOENT ? "no such program" : strerror((int)-pid));
      close_fd(in);
      close_fd(out);
      failed = 1;
    } else {
      pids[spawned++] = pid;
    }
  }
  close_fd(prev_in);
  close_fd(final_out);

  if (builtin_first) {
    if (!failed && kcmd(pl->text[0], builtin_out) != 0) {
      failed = 1;
    }
    close_fd(builtin_out);
  }

  int faulted = 0;
  long exit_code = 0;
  if (!background) {
    for (int i = 0; i < spawned; ++i) {
      faulted = 0;
      exit_code = waitx(pids[i], &faulted);
    }
  }
  if (!failed && spawned > 0) {
    say("pid: %ld\n", pids[spawned - 1]);
    if (!background) {
      say("exit_code: %ld\nfaulted: %s\n", exit_code, faulted ? "true" : "false");
    }
  }
  return failed;
}

static int run_line(char* line) {
  Pipeline pl;
  const char* error = parse_pipeline(line, &pl);
  if (error != NULL) {
    say("%s\n", error);
    return 1;
  }
  int builtin_first = 0;
  for (int i = 0; i < pl.count; ++i) {
    if (is_run_prefix(pl.text[i])) {
      continue;
    }
    char name[32];
    first_word(pl.text[i], name, sizeof(name));
    if (!is_command(name)) {
      continue;
    }
    if (i != 0) {
      say("only the first command of a pipeline can be built in\n");
      return 1;
    }
    builtin_first = 1;
  }
  if (pl.count == 1 && !pl.has_in && !pl.has_out && pl.text[0][0] == '\0') {
    return 0;
  }
  return run_pipeline(&pl, builtin_first);
}

int main(void) {
  if (load_commands() != 0) {
    say("ksh: out of memory\n");
    return 1;
  }
  for (;;) {
    reload_history();
    term_raw(1);
    print_prompt();
    const int ok = read_line();
    term_raw(0);
    if (!ok) {
      return 1;
    }
    if (g_too_long) {
      say("line too long\n");
      continue;
    }
    history_add(g_buf);
    if (strcmp(g_buf, "exit") == 0) {
      return 0;
    }
    run_line(g_buf);
  }
}
