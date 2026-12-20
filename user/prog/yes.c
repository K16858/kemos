#include <string.h>
#include <unistd.h>

int main(int argc, char** argv) {
  const char* word = argc > 1 ? argv[1] : "y";
  char line[128];
  size_t n = strlen(word) < sizeof(line) - 1 ? strlen(word) : sizeof(line) - 2;
  memcpy(line, word, n);
  line[n++] = '\n';
  while (write(1, line, n) == (ssize_t)n) {
  }
  return 1;
}
