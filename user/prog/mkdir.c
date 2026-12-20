#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: mkdir <path>\n");
    return 2;
  }
  if (mkdir(argv[1], 0755) < 0) {
    printf("mkdir: cannot create %s: %s\n", argv[1], strerror(errno));
    return 1;
  }
  return 0;
}
