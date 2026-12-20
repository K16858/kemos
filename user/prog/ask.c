#include <stdio.h>
#include <string.h>

int main(void) {
  char line[64];
  printf("name? ");
  if (fgets(line, sizeof(line), stdin) == NULL) {
    return 1;
  }
  line[strcspn(line, "\n")] = '\0';
  printf("hi, %s!\n", line);
  return 0;
}
