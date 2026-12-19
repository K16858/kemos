#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: writefile <path> <text>\n");
    return 2;
  }
  long fd = open(argv[1], O_WRITE | O_CREATE | O_TRUNC);
  if (fd < 0) {
    printf("writefile: cannot open %s\n", argv[1]);
    return 1;
  }
  size_t len = strlen(argv[2]);
  long n = write((int)fd, argv[2], len);
  close((int)fd);
  if (n != (long)len) {
    printf("writefile: write error\n");
    return 1;
  }
  return 0;
}
