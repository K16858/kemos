#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned long Parse(const char* s) {
  unsigned long v = 0;
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (unsigned long)(*s++ - '0');
  }
  return v;
}

static char buf[65536];

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: tail <path> <offset>\n");
    return 2;
  }
  int fd = open(argv[1], O_RDONLY);
  if (fd < 0 || lseek(fd, (off_t)Parse(argv[2]), SEEK_SET) < 0) {
    printf("tail: cannot read %s: %s\n", argv[1], strerror(errno));
    return 1;
  }
  long n;
  while ((n = read(fd, buf, sizeof(buf))) > 0) {
    write(1, buf, (size_t)n);
  }
  close(fd);
  if (n < 0) {
    printf("tail: read error %s: %s\n", argv[1], strerror(errno));
    return 1;
  }
  return 0;
}
