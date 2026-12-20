#pragma once

#include <stddef.h>

#include "syscall_numbers.h"

typedef long ssize_t;
typedef long off_t;

__attribute__((noreturn)) void _exit(int code);
ssize_t read(int fd, void* buf, size_t len);
ssize_t write(int fd, const void* buf, size_t len);
int close(int fd);
off_t lseek(int fd, off_t offset, int whence);
int unlink(const char* path);
int isatty(int fd);
long getpid(void);
char* getcwd(char* buf, size_t size);
int chdir(const char* path);
