#include <stdio.h>
#include <stdlib.h>

#include "ulib.h"

#define HOST_IP ((10ul << 24) | (0ul << 16) | (2ul << 8) | 2ul)
#define TIMEOUT_MS 5000

// sockfault <port> <count>: 10.0.2.2:<port> へcount本のTCPをつないでから、閉じずにNULLを書いて死ぬ
int main(int argc, char** argv) {
  if (argc != 3) {
    printf("usage: sockfault <port> <count>\n");
    return 2;
  }
  int count = atoi(argv[2]);
  for (int i = 0; i < count; ++i) {
    long fd = tcp_connect(HOST_IP, (unsigned)atoi(argv[1]), TIMEOUT_MS);
    if (fd < 0) {
      printf("sockfault: connect %d: %ld\n", i, fd);
      return 1;
    }
  }
  printf("sockfault: %d connected\n", count);
  fflush(stdout);
  *(volatile int*)0 = 1;
  return 0;
}
