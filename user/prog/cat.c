#include "ulib.h"

int main(int argc, char** argv) {
  if (argc < 2) {
    printf("usage: cat <path>...\n");
    return 2;
  }
  for (int i = 1; i < argc; ++i) {
    long fd = open(argv[i], O_READ);
    if (fd < 0) {
      printf("cat: cannot open %s\n", argv[i]);
      return 1;
    }
    char buf[256];
    long n;
    while ((n = read((int)fd, buf, sizeof(buf))) > 0) {
      write(1, buf, (size_t)n);
    }
    close((int)fd);
    if (n < 0) {
      printf("cat: read error %s\n", argv[i]);
      return 1;
    }
  }
  return 0;
}
