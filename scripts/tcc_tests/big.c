#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

struct Node {
  int value;
  struct Node* next;
};

static int Compare(const void* a, const void* b) {
  return *(const int*)a - *(const int*)b;
}

int main(void) {
  struct Node* head = NULL;
  for (int i = 1; i <= 5; ++i) {
    struct Node* n = malloc(sizeof(*n));
    n->value = i * i;
    n->next = head;
    head = n;
  }
  int sum = 0;
  for (struct Node* n = head; n != NULL; n = n->next) {
    sum += n->value;
  }
  printf("sum=%d\n", sum);

  int values[] = {5, 3, 9, 1, 7};
  qsort(values, 5, sizeof(int), Compare);
  printf("sorted=%d,%d,%d,%d,%d\n", values[0], values[1], values[2], values[3], values[4]);

  double x = 2.0 / 3.0;
  long double ld = 1.0L / 3.0L;
  printf("float=%f %.3f %d\n", x * 3.0, x, (int)(ld * 3.0L + 0.5L));
  printf("ldexp=%f u64=%lu\n", ldexp(1.5, 4), (unsigned long)UINT64_MAX);

  FILE* f = fopen("/tcc_out/big.txt", "w");
  fprintf(f, "line %d %s\n", 42, "text");
  fclose(f);
  char buf[64];
  f = fopen("/tcc_out/big.txt", "r");
  fgets(buf, sizeof(buf), f);
  fclose(f);
  printf("file=%s", buf);
  return strlen(buf) == 13 ? 0 : 1;
}
