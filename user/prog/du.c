#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ulib.h"

static int g_summary;
static int g_status;

static unsigned long kib(unsigned long bytes) { return (bytes + 1023) / 1024; }

static unsigned long walk(char* path, size_t len, int top) {
  size_t count;
  struct UserDirent* entries = read_dir_all(path, &count);
  if (entries == NULL) {
    printf("du: cannot read %s: %s\n", path, strerror(errno));
    g_status = 1;
    return 0;
  }
  const size_t base = len > 0 && path[len - 1] == '/' ? len : len + 1;
  unsigned long total = 0;
  for (size_t i = 0; i < count; ++i) {
    const size_t n = strlen(entries[i].name);
    if (!entries[i].is_dir) {
      total += entries[i].size;
    } else if (base + n >= 256) {
      printf("du: path too long: %s/%s\n", path, entries[i].name);
      g_status = 1;
    } else {
      path[base - 1] = '/';
      memcpy(path + base, entries[i].name, n + 1);
      total += walk(path, base + n, 0);
      path[len] = '\0';
    }
  }
  free(entries);
  if (!g_summary || top) {
    printf("%lu %s\n", kib(total), path);
  }
  return total;
}

int main(int argc, char** argv) {
  int i = 1;
  if (i < argc && strcmp(argv[i], "-s") == 0) {
    g_summary = 1;
    ++i;
  }
  if (argc - i > 1) {
    printf("usage: du [-s] [path]\n");
    return 2;
  }
  char path[256];
  const char* start = i < argc ? argv[i] : ".";
  if (strlen(start) >= sizeof(path)) {
    printf("du: path too long\n");
    return 2;
  }
  strcpy(path, start);
  struct stat st;
  if (stat(path, &st) < 0) {
    printf("du: cannot stat %s: %s\n", path, strerror(errno));
    return 1;
  }
  if (!S_ISDIR(st.st_mode)) {
    printf("%lu %s\n", kib(st.st_size), path);
    return 0;
  }
  walk(path, strlen(path), 1);
  return g_status;
}
