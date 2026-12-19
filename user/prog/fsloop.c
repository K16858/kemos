#include "ulib.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: fsloop <path>\n");
    return 2;
  }
  char buf[64];
  for (unsigned long i = 0;; ++i) {
    long fd = open(argv[1], O_WRITE | O_CREATE | O_TRUNC);
    if (fd < 0 || write((int)fd, "fsloop-data-0123456789", 22) != 22) {
      printf("fsloop: write failed at %lu\n", i);
      return 1;
    }
    close((int)fd);
    fd = open(argv[1], O_READ);
    if (fd < 0 || read((int)fd, buf, sizeof(buf)) != 22) {
      printf("fsloop: read failed at %lu\n", i);
      return 1;
    }
    close((int)fd);
  }
}
