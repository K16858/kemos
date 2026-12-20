#include <stdio.h>
#include <unistd.h>

int main(void) {
  char buf[256];
  long lines = 0, bytes = 0, n;
  while ((n = read(0, buf, sizeof(buf))) > 0) {
    bytes += n;
    for (long i = 0; i < n; ++i) {
      lines += buf[i] == '\n';
    }
  }
  printf("%ld %ld\n", lines, bytes);
  return n < 0;
}
