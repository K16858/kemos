#include <stdio.h>
#include <unistd.h>

#include "ulib.h"

#define STEPS 600000

static long Parse(const char* s) {
  long v = 0;
  while (*s >= '0' && *s <= '9') {
    v = v * 10 + (*s++ - '0');
  }
  return v;
}

int main(int argc, char** argv) {
  const long scale = argc > 1 ? Parse(argv[1]) % 5 + 1 : getpid() % 5 + 1;
  double sum = 0.0;
  double pi = 0.0;
  double sign = 1.0;
  for (long i = 1; i <= STEPS; ++i) {
    sum += (double)i * (double)scale * 0.5;
    pi += sign / (double)(2 * i - 1);
    sign = -sign;
    if (i % 100000 == 0) {
      sleep_ms(2);
    }
  }
  pi *= 4.0;
  const long expect = scale * STEPS * (STEPS + 1) / 4;
  const long micro = (long)(pi * 1000000.0);
  int ok = (long)sum == expect && micro >= 3141590 && micro <= 3141593;
  char frac[7];
  for (int i = 5, v = (int)(micro % 1000000); i >= 0; --i, v /= 10) {
    frac[i] = (char)('0' + v % 10);
  }
  frac[6] = '\0';
  printf("fpu %s scale=%ld sum=%ld pi=%ld.%s\n", ok ? "ok" : "BAD", scale,
         (long)sum, micro / 1000000, frac);
  return ok ? 0 : 1;
}
