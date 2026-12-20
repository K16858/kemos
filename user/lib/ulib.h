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

static inline long syscall4(long number, long a1, long a2, long a3, long a4) {
  long ret;
  register long r10 __asm__("r10") = a4;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                   : "rcx", "r11", "memory");
  return ret;
}

__attribute__((noreturn)) void exit(int code);
long write(int fd, const void* buf, size_t len);
long read(int fd, void* buf, size_t len);
long getpid(void);
long sleep_ms(unsigned long ms);
unsigned long uptime_ms(void);
long open(const char* path, int flags);
long close(int fd);
long lseek(int fd, unsigned long offset);
long stat(const char* path, struct UserStat* st);
long readdir(int fd, struct UserDirent* entry);
long mkdir(const char* path);
long unlink(const char* path);
long spawn(const char* path, const char* const* argv);
long wait(long pid);
// IPv4アドレスは a<<24|b<<16|c<<8|d。timeout_msは接続とそのfdの受信待ちの上限
long dns_resolve(const char* name);
long tcp_connect(unsigned long ip, unsigned port, unsigned long timeout_ms);
long tls_connect(unsigned long ip, unsigned port, const char* host,
                 unsigned long timeout_ms);

long svc_heartbeat(void);

const char* strerror(long err);
size_t strlen(const char* s);
int strcmp(const char* a, const char* b);
void* memset(void* dst, int c, size_t n);
void* memcpy(void* dst, const void* src, size_t n);

// %s %c %d %u %x と l 修飾(%ld %lu %lx)、%% だけ対応
int printf(const char* format, ...);
