#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// fault: NULLを読み書き / fault ud: #UD / fault gp: 特権命令で#GP /
// fault ptr: 不正なポインタをwriteへ渡してエラーが返ることを確認
int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "ud") == 0) {
    __asm__ volatile("ud2");
  } else if (argc > 1 && strcmp(argv[1], "gp") == 0) {
    __asm__ volatile("cli");
  } else if (argc > 1 && strcmp(argv[1], "ptr") == 0) {
    long n = write(1, (void*)0, 4);
    printf("null: %ld errno %d\n", n, errno);
    n = write(1, (void*)0xffffffff80100000ul, 4);
    printf("kernel: %ld errno %d\n", n, errno);
    n = write(1, (void*)0x7ffffffffff0ul, 64);
    printf("wrap: %ld errno %d\n", n, errno);
    return 0;
  }
  printf("about to dereference NULL\n");
  *(volatile int*)0 = 1;
  return 0;
}
