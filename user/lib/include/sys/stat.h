#pragma once

#define S_IFDIR 0040000
#define S_IFREG 0100000
#define S_ISDIR(m) (((m) & 0170000) == S_IFDIR)
#define S_ISREG(m) (((m) & 0170000) == S_IFREG)

struct stat {
  unsigned long st_size;
  unsigned int st_mode;
};

int stat(const char* path, struct stat* st);
int mkdir(const char* path, unsigned int mode);
