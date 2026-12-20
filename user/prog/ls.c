#include "ulib.h"

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "/";
  struct UserStat st;
  long err = stat(path, &st);
  if (err < 0) {
    printf("ls: cannot stat %s: %s\n", path, strerror(err));
    return 1;
  }
  if (!st.is_dir) {
    printf("%s %u\n", path, st.size);
    return 0;
  }
  long fd = open(path, OPEN_READ);
  if (fd < 0) {
    printf("ls: cannot open %s: %s\n", path, strerror(fd));
    return 1;
  }
  struct UserDirent entry;
  long got;
  while ((got = readdir((int)fd, &entry)) > 0) {
    if (entry.is_dir) {
      printf("%s/\n", entry.name);
    } else {
      printf("%s %u\n", entry.name, entry.size);
    }
  }
  close((int)fd);
  if (got < 0) {
    printf("ls: read error %s: %s\n", path, strerror(got));
    return 1;
  }
  return 0;
}
