#include <stdio.h>
#include "ulib.h"

int main(void) {
  unsigned long start = uptime_ms();
  sleep_ms(50);
  printf("slept=%d\n", uptime_ms() - start >= 50);
  const char* argv[] = {"/bin/hello", "x", 0};
  const long pid = spawn("/bin/hello", argv);
  printf("spawned=%d exit=%ld\n", pid > 0, wait(pid));
  return 0;
}
