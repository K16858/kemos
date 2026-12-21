#include <stdio.h>

#include "ulib.h"

// コンソールのシェル専用のシステムコールと、agentの起動を試した結果(負のerrno)を表示する
int main(void) {
  char buf[64];
  const char* agent[] = {"agent", NULL};
  printf("kcmd=%ld\n", kcmd("echo hi", -1));
  printf("names=%ld\n", names(NAMES_COMMANDS, 0, buf, sizeof(buf)));
  printf("history_add=%ld\n", history_add("echo hi"));
  printf("agent=%ld\n", spawnx(agent, -1, -1, 0));
  return 0;
}
