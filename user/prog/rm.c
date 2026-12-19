#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: rm <path>\n");
    return 2;
  }
  long err = unlink(argv[1]);
  if (err < 0) {
    printf("rm: cannot remove %s: %s\n", argv[1], strerror(err));
    return 1;
  }
  return 0;
}
