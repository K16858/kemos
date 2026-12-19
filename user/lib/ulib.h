#pragma once

#include <stddef.h>
#include <stdint.h>

#include "syscall_numbers.h"

static inline long syscall3(long number, long a1, long a2, long a3) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                   : "rcx", "r11", "memory");
  return ret;
}

__attribute__((noreturn)) void exit(int code);
long write(int fd, const void* buf, size_t len);
long read(int fd, void* buf, size_t len);
long getpid(void);
long sleep_ms(unsigned long ms);
unsigned long uptime_ms(void);

size_t strlen(const char* s);
int strcmp(const char* a, const char* b);
void* memset(void* dst, int c, size_t n);
void* memcpy(void* dst, const void* src, size_t n);

// %s %c %d %u %x と l 修飾(%ld %lu %lx)、%% だけ対応
int printf(const char* format, ...);
