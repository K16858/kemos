#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: rm <path>\n");
    return 2;
  }
  if (unlink(argv[1]) < 0) {
    printf("rm: cannot remove %s\n", argv[1]);
    return 1;
  }
  return 0;
}
