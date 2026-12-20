#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char** argv) {
  char buf[256];
  if (getcwd(buf, sizeof(buf)) == NULL) {
    printf("getcwd failed\n");
    return 1;
  }
  printf("cwd=%s\n", buf);
  if (argc < 2) {
    return 0;
  }
  if (chdir(argv[1]) != 0) {
    printf("chdir failed\n");
    return 1;
  }
  getcwd(buf, sizeof(buf));
  printf("after=%s\n", buf);
  char resolved[256];
  if (argc > 2 && realpath(argv[2], resolved) != NULL) {
    printf("real=%s\n", resolved);
  }
  return 0;
}
