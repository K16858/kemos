#include "ulib.h"

// fault: NULLを読み書き / fault ud: #UD / fault gp: 特権命令で#GP /
// fault ptr: 不正なポインタをwriteへ渡してエラーが返ることを確認
int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "ud") == 0) {
    __asm__ volatile("ud2");
  } else if (argc > 1 && strcmp(argv[1], "gp") == 0) {
    __asm__ volatile("cli");
  } else if (argc > 1 && strcmp(argv[1], "ptr") == 0) {
    printf("null: %ld\n", write(1, (void*)0, 4));
    printf("kernel: %ld\n", write(1, (void*)0xffffffff80100000ul, 4));
    printf("wrap: %ld\n", write(1, (void*)0x7ffffffffff0ul, 64));
    return 0;
  }
  printf("about to dereference NULL\n");
  *(volatile int*)0 = 1;
  return 0;
}
