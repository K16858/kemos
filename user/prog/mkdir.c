#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: mkdir <path>\n");
    return 2;
  }
  if (mkdir(argv[1]) < 0) {
    printf("mkdir: cannot create %s\n", argv[1]);
    return 1;
  }
  return 0;
}
