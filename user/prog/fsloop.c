#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: fsloop <path>\n");
    return 2;
  }
  char buf[64];
  for (unsigned long i = 0;; ++i) {
    long fd = open(argv[1], OPEN_WRITE | OPEN_CREATE | OPEN_TRUNC);
    long n = fd < 0 ? fd : write((int)fd, "fsloop-data-0123456789", 22);
    if (n != 22) {
      printf("fsloop: write failed at %lu: %s\n", i, strerror(n));
      return 1;
    }
    close((int)fd);
    fd = open(argv[1], OPEN_READ);
    n = fd < 0 ? fd : read((int)fd, buf, sizeof(buf));
    if (n != 22) {
      printf("fsloop: read failed at %lu: %s\n", i, strerror(n));
      return 1;
    }
    close((int)fd);
  }
}
