#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: rm <path>\n");
    return 2;
  }
  if (unlink(argv[1]) < 0) {
    printf("rm: cannot remove %s: %s\n", argv[1], strerror(errno));
    return 1;
  }
  return 0;
}
