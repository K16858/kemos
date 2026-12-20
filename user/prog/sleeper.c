#include <stdio.h>

#include "ulib.h"

int main(void) {
  for (int i = 0; i < 3; ++i) {
    sleep_ms(300);
    printf("uptime: %lu ms\n", uptime_ms());
  }
  return 0;
}
