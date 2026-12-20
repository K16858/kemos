#include <stdio.h>
#include <string.h>

#include "ulib.h"

#define OUT_MAX 1536

int main(int argc, char** argv) {
  char line[SHELL_LINE_MAX];
  char out[OUT_MAX];
  size_t n = 0;
  for (int i = 1; i < argc; ++i) {
    size_t len = strlen(argv[i]);
    if (n + len + 2 > sizeof(line)) {
      printf("shellrun: line too long\n");
      return 2;
    }
    if (i > 1) {
      line[n++] = ' ';
    }
    memcpy(line + n, argv[i], len);
    n += len;
  }
  line[n] = '\0';
  long len = shell_run(line, out, sizeof(out));
  if (len < 0) {
    printf("shellrun: %ld\n", len);
    return 1;
  }
  fwrite(out, 1, (size_t)len, stdout);
  return 0;
}
