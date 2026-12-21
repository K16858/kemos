#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"

static int g_reverse, g_numeric;

static int compare(const void* a, const void* b) {
  const char* x = *(const char* const*)a;
  const char* y = *(const char* const*)b;
  int order = 0;
  if (g_numeric) {
    const long nx = strtol(x, NULL, 10);
    const long ny = strtol(y, NULL, 10);
    order = nx < ny ? -1 : nx > ny;
  }
  if (order == 0) {
    order = strcmp(x, y);
  }
  return g_reverse ? -order : order;
}

int main(int argc, char** argv) {
  int i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; ++i) {
    for (const char* f = argv[i] + 1; *f != '\0'; ++f) {
      if (*f == 'r') {
        g_reverse = 1;
      } else if (*f == 'n') {
        g_numeric = 1;
      } else {
        printf("usage: sort [-r] [-n] [file...]\n");
        return 2;
      }
    }
  }
  char* text = NULL;
  size_t used = 0;
  for (int n = 0; n < (i < argc ? argc - i : 1); ++n) {
    const char* name = i < argc ? argv[i + n] : NULL;
    const int fd = name != NULL ? open(name, O_RDONLY) : 0;
    size_t len;
    char* data = fd >= 0 ? read_all(fd, &len) : NULL;
    if (name != NULL && fd >= 0) {
      close(fd);
    }
    char* grown = data != NULL ? realloc(text, used + len + 2) : NULL;
    if (grown == NULL) {
      printf("sort: cannot read %s: %s\n", name != NULL ? name : "input",
             strerror(errno));
      return 2;
    }
    text = grown;
    memcpy(text + used, data, len);
    used += len;
    if (len > 0 && data[len - 1] != '\n') {
      text[used++] = '\n';
    }
    text[used] = '\0';
    free(data);
  }
  size_t count = 0;
  for (size_t k = 0; k < used; ++k) {
    count += text[k] == '\n';
  }
  char** lines = malloc((count + 1) * sizeof(char*));
  if (lines == NULL) {
    printf("sort: out of memory\n");
    return 2;
  }
  size_t n = 0;
  for (char* line = text; n < count; ++n) {
    char* end = strchr(line, '\n');
    *end = '\0';
    lines[n] = line;
    line = end + 1;
  }
  qsort(lines, count, sizeof(char*), compare);
  for (n = 0; n < count; ++n) {
    puts(lines[n]);
  }
  return 0;
}
