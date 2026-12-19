#include "ulib.h"

static unsigned long Parse(const char* s) {
  unsigned long v = 0;
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (unsigned long)(*s++ - '0');
  }
  return v;
}

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: tail <path> <offset>\n");
    return 2;
  }
  long fd = open(argv[1], O_READ);
  if (fd < 0 || lseek((int)fd, Parse(argv[2])) < 0) {
    printf("tail: cannot read %s\n", argv[1]);
    return 1;
  }
  char buf[256];
  long n;
  while ((n = read((int)fd, buf, sizeof(buf))) > 0) {
    write(1, buf, (size_t)n);
  }
  close((int)fd);
  return n < 0 ? 1 : 0;
}
