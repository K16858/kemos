#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv) {
  if (argc != 2) {
    printf("usage: fsloop <path>\n");
    return 2;
  }
  char buf[64];
  for (unsigned long i = 0;; ++i) {
    int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC);
    long n = fd < 0 ? -1 : write(fd, "fsloop-data-0123456789", 22);
    if (n != 22) {
      printf("fsloop: write failed at %lu: %s\n", i, strerror(errno));
      return 1;
    }
    close(fd);
    fd = open(argv[1], O_RDONLY);
    n = fd < 0 ? -1 : read(fd, buf, sizeof(buf));
    if (n != 22) {
      printf("fsloop: read failed at %lu: %s\n", i, strerror(errno));
      return 1;
    }
    close(fd);
  }
}
