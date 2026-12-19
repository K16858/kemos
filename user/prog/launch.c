#include "ulib.h"

int main(int argc, char** argv) {
  if (argc < 2) {
    printf("usage: launch <path> [args...]\n");
    return 2;
  }
  long pid = spawn(argv[1], (const char* const*)&argv[1]);
  if (pid < 0) {
    printf("launch: cannot spawn %s\n", argv[1]);
    return 1;
  }
  long code = wait(pid);
  printf("child %ld exited %ld\n", pid, code);
  return code < 0 ? 1 : 0;
}
