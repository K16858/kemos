#include <stdio.h>
#include <unistd.h>

#include "ulib.h"

int main(void) {
  long size = term_size();
  term_raw(1);
  printf("\x1b[2J\x1b[3;5Hsize %ldx%ld\x1b[5;1H\x1b[7mrev\x1b[0m!\x1b[?25l", size & 0xffff,
         size >> 16);
  fflush(stdout);
  char key[8];
  long n = read(0, key, sizeof(key));
  printf("\x1b[8;1Hgot %ld:", n);
  for (long i = 0; i < n; ++i) {
    printf(" %02x", (unsigned char)key[i]);
  }
  fflush(stdout);
  return 0;
}
