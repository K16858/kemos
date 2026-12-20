#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ulib.h"

#define CHUNK_MAX (1 << 20)

static unsigned char buf[CHUNK_MAX];
static unsigned char expect[CHUNK_MAX];

static void Fill(unsigned char* p, size_t n, size_t base) {
  for (size_t i = 0; i < n; ++i) {
    p[i] = (unsigned char)((base + i) * 31 + ((base + i) >> 8));
  }
}

int main(int argc, char** argv) {
  if (argc < 3 || argc > 4) {
    printf("usage: iobench <path> <KiB> [chunk]\n");
    return 2;
  }
  const size_t total = (size_t)atol(argv[2]) * 1024;
  const size_t chunk = argc == 4 ? (size_t)atol(argv[3]) : CHUNK_MAX;
  if (chunk == 0 || chunk > CHUNK_MAX) {
    printf("iobench: bad chunk\n");
    return 2;
  }
  int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) {
    printf("iobench: cannot open %s\n", argv[1]);
    return 1;
  }
  unsigned long t0 = uptime_ms();
  for (size_t off = 0; off < total; off += chunk) {
    const size_t n = total - off < chunk ? total - off : chunk;
    Fill(buf, n, off);
    if (write(fd, buf, n) != (long)n) {
      printf("iobench: write failed at %lu\n", (unsigned long)off);
      return 1;
    }
  }
  close(fd);
  const unsigned long write_ms = uptime_ms() - t0;

  fd = open(argv[1], O_RDONLY);
  if (fd < 0) {
    printf("iobench: cannot reopen %s\n", argv[1]);
    return 1;
  }
  t0 = uptime_ms();
  size_t bad = 0;
  for (size_t off = 0; off < total; off += chunk) {
    const size_t n = total - off < chunk ? total - off : chunk;
    if (read(fd, buf, n) != (long)n) {
      printf("iobench: read failed at %lu\n", (unsigned long)off);
      return 1;
    }
    Fill(expect, n, off);
    bad += memcmp(buf, expect, n) != 0;
  }
  close(fd);
  const unsigned long read_ms = uptime_ms() - t0;
  printf("iobench bytes=%lu write_ms=%lu read_ms=%lu verify=%s\n",
         (unsigned long)total, write_ms, read_ms, bad == 0 ? "ok" : "BAD");
  return bad == 0 ? 0 : 1;
}
