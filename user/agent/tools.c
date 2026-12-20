#include "tools.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ulib.h"

#define SHELL_SIZES 3
#define RESULT_MAX 32768
#define READ_DEFAULT 16384
#define READ_MAX 65536
#define SHOW_MAX 200

const ToolDef kTools[] = {
    {"shell",
     "Run one KEMOS shell command line and return its JSON result. Run help to list commands.",
     "{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\","
     "\"description\":\"The command line, for example: uptime, ls /, run hello\"}},"
     "\"required\":[\"command\"]}",
     1},
    {"read_file",
     "Read a file. Returns up to length bytes starting at offset.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},"
     "\"offset\":{\"type\":\"integer\",\"description\":\"Byte offset, default 0\"},"
     "\"length\":{\"type\":\"integer\",\"description\":\"Bytes to read, default 16384, at most 65536\"}},"
     "\"required\":[\"path\"]}",
     0},
    {"write_file",
     "Create or overwrite a file with the given content.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},"
     "\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}",
     1},
};

const int kToolCount = sizeof(kTools) / sizeof(kTools[0]);

static const char* g_protected;

void tool_protect(const char* path) { g_protected = path; }

const ToolDef* tool_find(const char* name) {
  for (int i = 0; i < kToolCount; ++i) {
    if (strcmp(kTools[i].name, name) == 0) {
      return &kTools[i];
    }
  }
  return NULL;
}

static char* message(const char* format, ...) __attribute__((format(printf, 1, 2)));

static char* message(const char* format, ...) {
  char text[256];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  return strdup(text);
}

static void append_shown(Buf* out, const char* s) {
  size_t n = strlen(s);
  for (size_t i = 0; i < n && i < SHOW_MAX; ++i) {
    buf_putc(out, s[i] == '\n' ? ' ' : s[i]);
  }
  if (n > SHOW_MAX) {
    buf_puts(out, "...");
  }
}

void tool_describe(const ToolCall* call, Buf* out) {
  Json* args = NULL;
  json_parse(call->args, strlen(call->args), &args);
  buf_puts(out, call->name);
  buf_puts(out, ": ");
  if (strcmp(call->name, "shell") == 0) {
    append_shown(out, json_string(json_get(args, "command"), "?"));
  } else if (strcmp(call->name, "write_file") == 0) {
    const Json* content = json_get(args, "content");
    append_shown(out, json_string(json_get(args, "path"), "?"));
    buf_printf(out, " (%lu bytes)\n  ", content != NULL ? (unsigned long)content->str_len : 0ul);
    append_shown(out, json_string(content, ""));
  } else {
    append_shown(out, call->args);
  }
  json_free(args);
}

static int is_protected(const char* path) {
  if (g_protected != NULL && strcasecmp(path, g_protected) == 0) {
    return 1;
  }
  for (const char* p = path; *p != '\0'; ++p) {
    if (strncasecmp(p, "kemos.con", 9) == 0) {
      return 1;
    }
  }
  return 0;
}

static char* run_shell(const Json* args, int* is_error) {
  const char* command = json_string(json_get(args, "command"), NULL);
  if (command == NULL) {
    *is_error = 1;
    return strdup("error: command is required");
  }
  unsigned long cap = 16384;
  for (int attempt = 0; attempt < SHELL_SIZES; ++attempt, cap *= 4) {
    char* out = malloc(cap + 1);
    if (out == NULL) {
      break;
    }
    long n = shell_run(command, out, cap);
    if (n >= 0) {
      while (n > 0 && out[n - 1] == '\n') {
        --n;
      }
      if (n > RESULT_MAX) {
        memcpy(out + RESULT_MAX, "\n[output truncated]", 20);
        n = RESULT_MAX + 19;
      }
      out[n] = '\0';
      return out;
    }
    free(out);
    if (n != -ERANGE) {
      *is_error = 1;
      return message("error: shell: %s", strerror((int)-n));
    }
  }
  *is_error = 1;
  return strdup("error: command output is too large");
}

static char* read_file(const Json* args, int* is_error) {
  const char* path = json_string(json_get(args, "path"), NULL);
  long offset = json_int(json_get(args, "offset"), 0);
  long length = json_int(json_get(args, "length"), READ_DEFAULT);
  *is_error = 1;
  if (path == NULL) {
    return strdup("error: path is required");
  }
  if (is_protected(path)) {
    return message("error: %s is protected", path);
  }
  if (offset < 0 || length < 1 || length > READ_MAX) {
    return strdup("error: offset must be >= 0 and length 1..65536");
  }
  struct stat st;
  if (stat(path, &st) != 0) {
    return message("error: %s: %s", path, strerror(errno));
  }
  if (S_ISDIR(st.st_mode)) {
    return message("error: %s is a directory", path);
  }
  int fd = open(path, O_RDONLY);
  if (fd < 0 || lseek(fd, offset, SEEK_SET) < 0) {
    char* text = message("error: %s: %s", path, strerror(errno));
    if (fd >= 0) {
      close(fd);
    }
    return text;
  }
  char* out = malloc((size_t)length + 96);
  if (out == NULL) {
    close(fd);
    return strdup("error: out of memory");
  }
  long n = read(fd, out, (size_t)length);
  close(fd);
  if (n < 0) {
    free(out);
    return message("error: %s: %s", path, strerror(errno));
  }
  *is_error = 0;
  if ((unsigned long)(offset + n) < st.st_size) {
    n += snprintf(out + n, 96, "\n[truncated: file has %lu bytes, returned %ld from offset %ld]",
                  st.st_size, n, offset);
  }
  out[n] = '\0';
  return out;
}

static char* write_file(const Json* args, int* is_error) {
  const char* path = json_string(json_get(args, "path"), NULL);
  const Json* content = json_get(args, "content");
  *is_error = 1;
  if (path == NULL || content == NULL || content->type != JSON_STRING) {
    return strdup("error: path and content are required");
  }
  if (is_protected(path)) {
    return message("error: %s is protected", path);
  }
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) {
    return message("error: %s: %s", path, strerror(errno));
  }
  long n = write(fd, content->str, content->str_len);
  int saved = errno;
  close(fd);
  if (n < 0 || (size_t)n != content->str_len) {
    return message("error: %s: %s", path, n < 0 ? strerror(saved) : "short write");
  }
  *is_error = 0;
  return message("wrote %lu bytes to %s", (unsigned long)content->str_len, path);
}

char* tool_run(const ToolCall* call, int* is_error) {
  *is_error = 0;
  if (call->bad_args) {
    *is_error = 1;
    return strdup("error: arguments were not valid JSON");
  }
  Json* args = NULL;
  json_parse(call->args, strlen(call->args), &args);
  char* result;
  if (strcmp(call->name, "shell") == 0) {
    result = run_shell(args, is_error);
  } else if (strcmp(call->name, "read_file") == 0) {
    result = read_file(args, is_error);
  } else if (strcmp(call->name, "write_file") == 0) {
    result = write_file(args, is_error);
  } else {
    *is_error = 1;
    result = message("error: unknown tool %s", call->name);
  }
  json_free(args);
  return result;
}
