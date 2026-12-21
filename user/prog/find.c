#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ulib.h"

static const char* g_pattern;
static int g_status;

static int glob_match(const char* p, const char* s) {
  for (; *p != '\0'; ++p) {
    if (*p == '*') {
      do {
        if (glob_match(p + 1, s)) {
          return 1;
        }
      } while (*s++ != '\0');
      return 0;
    }
    if (*s == '\0' || (*p != '?' && *p != *s)) {
      return 0;
    }
    ++s;
  }
  return *s == '\0';
}

static void walk(char* path, size_t len, const char* name, int is_dir) {
  if (g_pattern == NULL || glob_match(g_pattern, name)) {
    printf("%s\n", path);
  }
  if (!is_dir) {
    return;
  }
  size_t count;
  struct UserDirent* entries = read_dir_all(path, &count);
  if (entries == NULL) {
    printf("find: cannot read %s: %s\n", path, strerror(errno));
    g_status = 1;
    return;
  }
  const size_t base = len > 0 && path[len - 1] == '/' ? len : len + 1;
  for (size_t i = 0; i < count; ++i) {
    const size_t n = strlen(entries[i].name);
    if (base + n >= 256) {
      printf("find: path too long: %s/%s\n", path, entries[i].name);
      g_status = 1;
      continue;
    }
    path[base - 1] = '/';
    memcpy(path + base, entries[i].name, n + 1);
    walk(path, base + n, entries[i].name, entries[i].is_dir);
    path[len] = '\0';
  }
  free(entries);
}

int main(int argc, char** argv) {
  if (argc == 4 && strcmp(argv[2], "-name") == 0) {
    g_pattern = argv[3];
  } else if (argc != 2) {
    printf("usage: find <dir> [-name pattern]\n");
    return 2;
  }
  char path[256];
  if (strlen(argv[1]) >= sizeof(path)) {
    printf("find: path too long\n");
    return 2;
  }
  strcpy(path, argv[1]);
  struct stat st;
  if (stat(path, &st) < 0) {
    printf("find: cannot stat %s: %s\n", path, strerror(errno));
    return 1;
  }
  const char* name = strrchr(path, '/');
  walk(path, strlen(path), name != NULL ? name + 1 : path, S_ISDIR(st.st_mode));
  return g_status;
}
