#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: writefile <path> <text>\n");
    return 2;
  }
  long fd = open(argv[1], OPEN_WRITE | OPEN_CREATE | OPEN_TRUNC);
  if (fd < 0) {
    printf("writefile: cannot open %s: %s\n", argv[1], strerror(fd));
    return 1;
  }
  size_t len = strlen(argv[2]);
  long n = write((int)fd, argv[2], len);
  close((int)fd);
  if (n != (long)len) {
    printf("writefile: write error: %s\n", strerror(n));
    return 1;
  }
  return 0;
}
