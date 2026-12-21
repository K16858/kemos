#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ulib.h"

int errno;

static long Result(long r) {
  if (r < 0) {
    errno = (int)-r;
    return -1;
  }
  return r;
}

void _exit(int code) {
  syscall3(SYS_EXIT, code, 0, 0);
  for (;;) {
  }
}

ssize_t write(int fd, const void* buf, size_t len) {
  return Result(syscall3(SYS_WRITE, fd, (long)buf, (long)len));
}

ssize_t read(int fd, void* buf, size_t len) {
  return Result(syscall3(SYS_READ, fd, (long)buf, (long)len));
}

long getpid(void) { return syscall3(SYS_GETPID, 0, 0, 0); }

long sleep_ms(unsigned long ms) {
  return syscall3(SYS_SLEEP_MS, (long)ms, 0, 0);
}

unsigned long uptime_ms(void) {
  return (unsigned long)syscall3(SYS_UPTIME_MS, 0, 0, 0);
}

int open(const char* path, int flags, ...) {
  int kernel_flags = (flags & O_CREAT ? OPEN_CREATE : 0) |
                     (flags & O_TRUNC ? OPEN_TRUNC : 0) |
                     (flags & O_APPEND ? OPEN_APPEND : 0);
  switch (flags & 3) {
    case O_RDONLY:
      kernel_flags |= OPEN_READ;
      break;
    case O_WRONLY:
      kernel_flags |= OPEN_WRITE;
      break;
    default:
      kernel_flags |= OPEN_READ | OPEN_WRITE;
      break;
  }
  return (int)Result(syscall3(SYS_OPEN, (long)path, kernel_flags, 0));
}

int close(int fd) { return (int)Result(syscall3(SYS_CLOSE, fd, 0, 0)); }

off_t lseek(int fd, off_t offset, int whence) {
  return Result(syscall3(SYS_LSEEK, fd, offset, whence));
}

int stat(const char* path, struct stat* st) {
  struct UserStat raw;
  if (Result(syscall3(SYS_STAT, (long)path, (long)&raw, 0)) < 0) {
    return -1;
  }
  st->st_size = raw.size;
  st->st_mode = raw.is_dir ? S_IFDIR | 0755 : S_IFREG | 0644;
  return 0;
}

long readdir(int fd, struct UserDirent* entry) {
  return syscall3(SYS_READDIR, fd, (long)entry, 0);
}

char* read_all(int fd, size_t* len) {
  size_t cap = 4096;
  size_t used = 0;
  char* data = malloc(cap);
  while (data != NULL) {
    if (used + 1 == cap) {
      cap *= 2;
      char* grown = realloc(data, cap);
      if (grown == NULL) {
        free(data);
        return NULL;
      }
      data = grown;
    }
    const long n = read(fd, data + used, cap - used - 1);
    if (n < 0) {
      free(data);
      return NULL;
    }
    if (n == 0) {
      data[used] = '\0';
      *len = used;
      return data;
    }
    used += (size_t)n;
  }
  return NULL;
}

struct UserDirent* read_dir_all(const char* path, size_t* count) {
  const int fd = open(path, O_RDONLY);
  if (fd < 0) {
    return NULL;
  }
  size_t cap = 16;
  size_t used = 0;
  struct UserDirent* entries = malloc(cap * sizeof(*entries));
  for (;;) {
    if (entries != NULL && used == cap) {
      cap *= 2;
      struct UserDirent* grown = realloc(entries, cap * sizeof(*entries));
      if (grown == NULL) {
        free(entries);
      }
      entries = grown;
    }
    if (entries == NULL) {
      errno = ENOMEM;
      break;
    }
    const long got = readdir(fd, &entries[used]);
    if (got > 0) {
      ++used;
      continue;
    }
    if (got < 0) {
      errno = (int)-got;
      free(entries);
      entries = NULL;
    }
    break;
  }
  close(fd);
  *count = used;
  return entries;
}

int mkdir(const char* path, unsigned int mode) {
  (void)mode;
  return (int)Result(syscall3(SYS_MKDIR, (long)path, 0, 0));
}

int unlink(const char* path) {
  return (int)Result(syscall3(SYS_UNLINK, (long)path, 0, 0));
}

char* getcwd(char* buf, size_t size) {
  const long n = syscall3(SYS_GETCWD, (long)buf, (long)size, 0);
  if (n < 0) {
    errno = (int)-n;
    return NULL;
  }
  return buf;
}

int chdir(const char* path) {
  return (int)Result(syscall3(SYS_CHDIR, (long)path, 0, 0));
}

int isatty(int fd) { return fd >= 0 && fd <= 2; }

long spawn(const char* path, const char* const* argv) {
  return syscall3(SYS_SPAWN, (long)path, (long)argv, 0);
}

long pipe_open(int fds[2]) { return syscall3(SYS_PIPE, (long)fds, 0, 0); }

long spawnx(const char* const* argv, int in_fd, int out_fd, unsigned long flags) {
  return syscall4(SYS_SPAWNX, (long)argv, in_fd, out_fd, (long)flags);
}

long term_scroll(int lines) { return syscall3(SYS_TERM_SCROLL, lines, 0, 0); }

long kcmd(const char* line, int out_fd) {
  return syscall3(SYS_KCMD, (long)line, out_fd, 0);
}

long names(int kind, unsigned long index, char* buf, unsigned long cap) {
  return syscall4(SYS_NAMES, kind, (long)index, (long)buf, (long)cap);
}

long history_add(const char* line) {
  return syscall3(SYS_HISTORY_ADD, (long)line, 0, 0);
}

long waitx(long pid, int* faulted) {
  return syscall3(SYS_WAITX, pid, (long)faulted, 0);
}

long wait(long pid) { return syscall3(SYS_WAIT, pid, 0, 0); }

long dns_resolve(const char* name) {
  return syscall3(SYS_DNS_RESOLVE, (long)name, 0, 0);
}

long tcp_connect(unsigned long ip, unsigned port, unsigned long timeout_ms) {
  return syscall3(SYS_TCP_CONNECT, (long)ip, (long)port, (long)timeout_ms);
}

long tls_connect(unsigned long ip, unsigned port, const char* host,
                 unsigned long timeout_ms) {
  return syscall4(SYS_TLS_CONNECT, (long)ip, (long)port, (long)host,
                  (long)timeout_ms);
}

long shell_run(const char* line, char* buf, unsigned long cap) {
  return syscall3(SYS_SHELL, (long)line, (long)buf, (long)cap);
}

long config_get(const char* key, char* buf, unsigned long cap) {
  return syscall3(SYS_CONFIG_GET, (long)key, (long)buf, (long)cap);
}

long svc_heartbeat(void) { return syscall3(SYS_SVC_HEARTBEAT, 0, 0, 0); }

long term_raw(int on) { return syscall3(SYS_TERM_RAW, on, 0, 0); }

long term_read(char* buf, unsigned long cap) {
  return syscall3(SYS_TERM_READ, (long)buf, (long)cap, 0);
}

long term_size(void) { return syscall3(SYS_TERM_SIZE, 0, 0, 0); }

long cell_width(unsigned long codepoint) {
  return syscall3(SYS_CELL_WIDTH, (long)codepoint, 0, 0);
}
