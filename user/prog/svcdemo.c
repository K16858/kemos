#include <stdio.h>

#include "ulib.h"

// 動作は argv[0] の名前(拡張子を除く)で決まる: crash(例外で死ぬ) fail(exit 3) hang(心拍を止める)。それ以外は心拍を送り続ける
static int NameIs(const char* path, const char* name) {
  const char* base = path;
  for (const char* c = path; *c != '\0'; ++c) {
    if (*c == '/') {
      base = c + 1;
    }
  }
  while (*name != '\0' && *base == *name) {
    ++base;
    ++name;
  }
  return *name == '\0' && (*base == '\0' || *base == '.');
}

int main(int argc, char** argv) {
  (void)argc;
  printf("svcdemo: %s start\n", argv[0]);
  for (int i = 0; i < 3; ++i) {
    svc_heartbeat();
    sleep_ms(50);
  }
  if (NameIs(argv[0], "crash")) {
    *(volatile int*)0 = 1;
  }
  if (NameIs(argv[0], "fail")) {
    return 3;
  }
  const int hang = NameIs(argv[0], "hang");
  for (;;) {
    if (!hang) {
      svc_heartbeat();
    }
    sleep_ms(50);
  }
}
