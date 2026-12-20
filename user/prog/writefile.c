#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: writefile <path> <text>\n");
    return 2;
  }
  int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) {
    printf("writefile: cannot open %s: %s\n", argv[1], strerror(errno));
    return 1;
  }
  size_t len = strlen(argv[2]);
  long n = write(fd, argv[2], len);
  close(fd);
  if (n != (long)len) {
    printf("writefile: write error: %s\n", strerror(errno));
    return 1;
  }
  return 0;
}
