#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include "ulib.h"

// cfgtest [path...]: 各パスをopenした結果と、config_get("ai_provider")の結果を表示する
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    int fd = open(argv[i], O_RDONLY);
    printf("open %s: %s\n", argv[i], fd >= 0 ? "opened" : "failed");
  }
  char value[64];
  long n = config_get("ai_provider", value, sizeof(value));
  printf("config_get: %ld\n", n);
  return 0;
}
