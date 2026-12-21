#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"

static int g_icase;

static int atom_len(const char* p) {
  if (*p == '\\' && p[1] != '\0') {
    return 2;
  }
  if (*p == '[') {
    const char* q = p + 1;
    if (*q == '^') {
      ++q;
    }
    if (*q == ']') {
      ++q;
    }
    while (*q != '\0' && *q != ']') {
      ++q;
    }
    return (int)(q - p) + 1;
  }
  return 1;
}

static int valid(const char* p) {
  while (*p != '\0') {
    const int len = atom_len(p);
    if (*p == '[' && p[len - 1] != ']') {
      return 0;
    }
    p += len;
  }
  return 1;
}

static int in_set(const char* set, int len, int c) {
  int negate = set[1] == '^';
  int hit = 0;
  for (int i = 1 + negate; i < len - 1; ++i) {
    if (i + 2 < len - 1 && set[i + 1] == '-') {
      hit |= (unsigned char)set[i] <= c && c <= (unsigned char)set[i + 2];
      i += 2;
    } else {
      hit |= (unsigned char)set[i] == c;
    }
  }
  return hit != negate;
}

static int atom_match(const char* p, int len, int c) {
  if (*p == '.') {
    return 1;
  }
  if (*p == '[') {
    return in_set(p, len, c) ||
           (g_icase && (in_set(p, len, tolower(c)) || in_set(p, len, toupper(c))));
  }
  const int want = *p == '\\' ? p[1] : *p;
  return g_icase ? tolower(want) == tolower(c) : want == c;
}

static int match_here(const char* p, const char* s) {
  for (;;) {
    if (*p == '\0') {
      return 1;
    }
    const int len = atom_len(p);
    if (p[len] == '*') {
      const char* rest = p + len + 1;
      for (;;) {
        if (match_here(rest, s)) {
          return 1;
        }
        if (*s == '\0' || !atom_match(p, len, (unsigned char)*s)) {
          return 0;
        }
        ++s;
      }
    }
    if (*p == '$' && p[1] == '\0') {
      return *s == '\0';
    }
    if (*s == '\0' || !atom_match(p, len, (unsigned char)*s)) {
      return 0;
    }
    p += len;
    ++s;
  }
}

static int search(const char* pattern, const char* line) {
  if (*pattern == '^') {
    return match_here(pattern + 1, line);
  }
  do {
    if (match_here(pattern, line)) {
      return 1;
    }
  } while (*line++ != '\0');
  return 0;
}

static int g_invert, g_number, g_count;

static int grep_buffer(const char* pattern, char* data, const char* name) {
  long matches = 0;
  long number = 0;
  char* line = data;
  while (*line != '\0') {
    char* end = strchr(line, '\n');
    if (end != NULL) {
      *end = '\0';
    }
    ++number;
    if (search(pattern, line) != g_invert) {
      ++matches;
      if (!g_count) {
        if (name != NULL) {
          printf("%s:", name);
        }
        if (g_number) {
          printf("%ld:", number);
        }
        printf("%s\n", line);
      }
    }
    if (end == NULL) {
      break;
    }
    line = end + 1;
  }
  if (g_count) {
    if (name != NULL) {
      printf("%s:", name);
    }
    printf("%ld\n", matches);
  }
  return matches > 0;
}

int main(int argc, char** argv) {
  int i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; ++i) {
    for (const char* f = argv[i] + 1; *f != '\0'; ++f) {
      if (*f == 'i') {
        g_icase = 1;
      } else if (*f == 'v') {
        g_invert = 1;
      } else if (*f == 'n') {
        g_number = 1;
      } else if (*f == 'c') {
        g_count = 1;
      } else {
        printf("grep: unknown option -%c\n", *f);
        return 2;
      }
    }
  }
  if (i >= argc) {
    printf("usage: grep [-i] [-v] [-n] [-c] pattern [file...]\n");
    return 2;
  }
  const char* pattern = argv[i++];
  if (!valid(pattern)) {
    printf("grep: unterminated [ in pattern\n");
    return 2;
  }
  const int files = argc - i;
  int found = 0;
  int status = 0;
  for (int n = 0; n < (files > 0 ? files : 1); ++n) {
    const char* name = files > 0 ? argv[i + n] : NULL;
    const int fd = name != NULL ? open(name, O_RDONLY) : 0;
    size_t len;
    char* data = fd >= 0 ? read_all(fd, &len) : NULL;
    if (data == NULL) {
      printf("grep: cannot read %s: %s\n", name != NULL ? name : "input",
             strerror(errno));
      status = 2;
    } else {
      found |= grep_buffer(pattern, data, files > 1 ? name : NULL);
      free(data);
    }
    if (name != NULL && fd >= 0) {
      close(fd);
    }
  }
  return status != 0 ? status : !found;
}
