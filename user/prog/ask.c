#include "ulib.h"

int main(void) {
  char line[64];
  printf("name? ");
  long n = read(0, line, sizeof(line) - 1);
  if (n < 0) {
    return 1;
  }
  if (n > 0 && line[n - 1] == '\n') {
    --n;
  }
  line[n] = '\0';
  printf("hi, %s!\n", line);
  return 0;
}
