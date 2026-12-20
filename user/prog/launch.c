#include <stdio.h>
#include <string.h>

#include "ulib.h"

int main(int argc, char** argv) {
  int wait_child = !(argc > 1 && strcmp(argv[1], "-n") == 0);
  if (argc < 2 + !wait_child) {
    printf("usage: launch [-n] <path> [args...]\n");
    return 2;
  }
  char** child = &argv[2 - wait_child];
  long pid = spawn(child[0], (const char* const*)child);
  if (pid < 0) {
    printf("launch: cannot spawn %s: %s\n", child[0], strerror(pid));
    return 1;
  }
  if (!wait_child) {
    printf("child %ld started\n", pid);
    return 0;
  }
  long code = wait(pid);
  printf("child %ld exited %ld\n", pid, code);
  return code < 0 ? 1 : 0;
}
