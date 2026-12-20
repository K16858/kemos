#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ulib.h"

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "/";
  struct stat st;
  if (stat(path, &st) < 0) {
    printf("ls: cannot stat %s: %s\n", path, strerror(errno));
    return 1;
  }
  if (!S_ISDIR(st.st_mode)) {
    printf("%s %lu\n", path, st.st_size);
    return 0;
  }
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    printf("ls: cannot open %s: %s\n", path, strerror(errno));
    return 1;
  }
  struct UserDirent entry;
  long got;
  while ((got = readdir(fd, &entry)) > 0) {
    if (entry.is_dir) {
      printf("%s/\n", entry.name);
    } else {
      printf("%s %u\n", entry.name, entry.size);
    }
  }
  close(fd);
  if (got < 0) {
    printf("ls: read error %s: %s\n", path, strerror(got));
    return 1;
  }
  return 0;
}
