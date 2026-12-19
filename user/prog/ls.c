#include "ulib.h"

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "/";
  struct UserStat st;
  if (stat(path, &st) < 0) {
    printf("ls: cannot stat %s\n", path);
    return 1;
  }
  if (!st.is_dir) {
    printf("%s %u\n", path, st.size);
    return 0;
  }
  long fd = open(path, O_READ);
  if (fd < 0) {
    printf("ls: cannot open %s\n", path);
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
  return got < 0 ? 1 : 0;
}
