#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char buf[65536];

int main(int argc, char** argv) {
  if (argc < 2) {
    printf("usage: cat <path>...\n");
    return 2;
  }
  for (int i = 1; i < argc; ++i) {
    int fd = open(argv[i], O_RDONLY);
    if (fd < 0) {
      printf("cat: cannot open %s: %s\n", argv[i], strerror(errno));
      return 1;
    }
    long n;
    while ((n = read((int)fd, buf, sizeof(buf))) > 0) {
      write(1, buf, (size_t)n);
    }
    close((int)fd);
    if (n < 0) {
      printf("cat: read error %s: %s\n", argv[i], strerror(errno));
      return 1;
    }
  }
  return 0;
}
