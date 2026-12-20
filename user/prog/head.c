#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char** argv) {
  long want = argc > 1 ? strtol(argv[1], NULL, 10) : 10;
  char c;
  while (want > 0 && read(0, &c, 1) == 1) {
    write(1, &c, 1);
    if (c == '\n') {
      --want;
    }
  }
  return 0;
}
