#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: mkdir <path>\n");
    return 2;
  }
  long err = mkdir(argv[1]);
  if (err < 0) {
    printf("mkdir: cannot create %s: %s\n", argv[1], strerror(err));
    return 1;
  }
  return 0;
}
