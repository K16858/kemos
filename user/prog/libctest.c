#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STRESS_SLOTS 256
#define STRESS_ROUNDS 20000

static int failures;

static void Check(int ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++failures;
  }
}

static void CheckStr(const char* got, const char* want, const char* what) {
  if (strcmp(got, want) != 0) {
    printf("FAIL %s: got \"%s\" want \"%s\"\n", what, got, want);
    ++failures;
  }
}

static void TestString(void) {
  char buf[32];
  Check(strlen("kemos") == 5, "strlen");
  Check(strcmp("a", "b") < 0 && strcmp("b", "a") > 0 && strcmp("x", "x") == 0,
        "strcmp");
  Check(strncmp("abcd", "abxx", 2) == 0 && strncmp("abcd", "abxx", 3) != 0,
        "strncmp");
  Check(strcasecmp("KeMoS", "kemos") == 0, "strcasecmp");
  strcpy(buf, "foo");
  strcat(buf, "bar");
  CheckStr(buf, "foobar", "strcpy/strcat");
  strncpy(buf, "abcdef", 3);
  Check(memcmp(buf, "abcbar", 6) == 0, "strncpy");
  Check(strchr("hello", 'l') == (char*)"hello" + 2 || strchr("hello", 'l') != NULL,
        "strchr");
  Check(strrchr("hello", 'l')[1] == 'o' && strchr("hello", 'z') == NULL,
        "strrchr");
  Check(strstr("hello world", "o w") != NULL && strstr("abc", "d") == NULL,
        "strstr");
  Check(strspn("aabbc", "ab") == 4 && strcspn("hello", "l") == 2, "strspn");
  memset(buf, 'x', sizeof(buf));
  memmove(buf + 1, buf, 8);
  buf[0] = 'a';
  Check(buf[1] == 'x' && buf[9] == 'x', "memmove overlap");
  char overlap[8] = "abcdefg";
  memmove(overlap + 2, overlap, 5);
  CheckStr(overlap, "ababcde", "memmove forward");
  char* d = strdup("dup");
  CheckStr(d, "dup", "strdup");
  free(d);
  Check(toupper('a') == 'A' && tolower('Z') == 'z' && isdigit('7') &&
            !isalpha('7') && isspace('\t') && isxdigit('f') && ispunct('!'),
        "ctype");
}

static void TestNumbers(void) {
  char* end;
  Check(strtol("  -123abc", &end, 10) == -123 && *end == 'a', "strtol");
  Check(strtol("0x1F", NULL, 0) == 31 && strtol("077", NULL, 0) == 63,
        "strtol base0");
  Check(strtoul("ffffffffffffffff", NULL, 16) == ~0ul, "strtoul max");
  errno = 0;
  strtol("99999999999999999999", NULL, 10);
  Check(errno == ERANGE, "strtol ERANGE");
  Check(atoi("42") == 42, "atoi");
  Check(strtod("3.5e2", &end) == 350.0 && *end == '\0', "strtod");
  Check(strtod("-0.125", NULL) == -0.125, "strtod negative");
  Check(strtod("1e-3", NULL) > 0.00099 && strtod("1e-3", NULL) < 0.00101,
        "strtod small");
}

static int CompareInts(const void* a, const void* b) {
  return *(const int*)a - *(const int*)b;
}

static void TestSort(void) {
  int v[64];
  for (int i = 0; i < 64; ++i) {
    v[i] = (i * 37) % 64;
  }
  qsort(v, 64, sizeof(int), CompareInts);
  int sorted = 1;
  for (int i = 0; i < 64; ++i) {
    sorted &= v[i] == i;
  }
  Check(sorted, "qsort");
  const int key = 17;
  const int* found = bsearch(&key, v, 64, sizeof(int), CompareInts);
  Check(found != NULL && *found == 17, "bsearch");
}

static void TestPrintf(void) {
  char buf[128];
  snprintf(buf, sizeof(buf), "%d|%5d|%-5d|%05d|%+d", -42, 42, 42, 42, 42);
  CheckStr(buf, "-42|   42|42   |00042|+42", "printf int");
  snprintf(buf, sizeof(buf), "%u|%x|%X|%#x|%o|%#o", 4000000000u, 255, 255, 255,
           8, 8);
  CheckStr(buf, "4000000000|ff|FF|0xff|10|010", "printf unsigned");
  snprintf(buf, sizeof(buf), "%ld|%lld|%lu|%llu|%zu", -5000000000L,
           -9000000000000000000LL, 5000000000UL, 18000000000000000000ULL,
           (size_t)7);
  CheckStr(buf, "-5000000000|-9000000000000000000|5000000000|18000000000000000000|7",
           "printf long");
  snprintf(buf, sizeof(buf), "%s|%10s|%-10s|%.3s|%c|%%", "abc", "abc", "abc",
           "abcdef", 'z');
  CheckStr(buf, "abc|       abc|abc       |abc|z|%", "printf string");
  snprintf(buf, sizeof(buf), "%.3d|%5.3d|%.0d|%hhd|%hd", 5, 5, 0, (signed char)-5,
           (short)-7);
  CheckStr(buf, "005|  005||-5|-7", "printf precision");
  snprintf(buf, sizeof(buf), "%*d|%-*d|%.*s", 4, 7, 4, 7, 2, "abcdef");
  CheckStr(buf, "   7|7   |ab", "printf star");
  snprintf(buf, sizeof(buf), "%p", (void*)0x1234);
  CheckStr(buf, "0x1234", "printf pointer");
  snprintf(buf, sizeof(buf), "%f|%.2f|%8.3f|%-8.1f|%e|%.0f", 3.14159, 2.0 / 3,
           -1.5, 9.96, 12345.678, 0.5);
  CheckStr(buf, "3.141590|0.67|  -1.500|10.0    |1.234568e+04|1", "printf float");
  snprintf(buf, sizeof(buf), "%g|%g|%g|%g|%g", 0.0001, 100000.0, 1000000.0,
           1.5, 1e-5);
  CheckStr(buf, "0.0001|100000|1e+06|1.5|1e-05", "printf %g");
  snprintf(buf, sizeof(buf), "%.1f|%.3f|%f", 0.05, 1e-10, 1e15);
  CheckStr(buf, "0.1|0.000|1000000000000000.000000", "printf f edge");
  const int n = snprintf(buf, 5, "%s", "truncated");
  Check(n == 9 && strcmp(buf, "trun") == 0, "snprintf truncation");
  Check(snprintf(NULL, 0, "%d%d", 12, 345) == 5, "snprintf size query");
}

static void TestMalloc(void) {
  void* slots[STRESS_SLOTS] = {0};
  unsigned char tag[STRESS_SLOTS] = {0};
  size_t size[STRESS_SLOTS] = {0};
  unsigned seed = 12345;
  int corrupt = 0;
  for (int round = 0; round < STRESS_ROUNDS; ++round) {
    seed = seed * 1103515245u + 12345u;
    const int i = (int)((seed >> 8) % STRESS_SLOTS);
    unsigned char* p = slots[i];
    if (p != NULL) {
      for (size_t k = 0; k < size[i]; ++k) {
        corrupt |= p[k] != tag[i];
      }
    }
    seed = seed * 1103515245u + 12345u;
    const size_t want = (seed >> 8) % 3000;
    const int op = (int)((seed >> 4) % 3);
    if (op == 0) {
      free(p);
      slots[i] = NULL;
    } else {
      unsigned char* q = op == 1 || p == NULL ? malloc(want) : realloc(p, want);
      if (q == NULL) {
        printf("FAIL malloc returned NULL\n");
        ++failures;
        return;
      }
      if (op == 1) {
        free(p);
      }
      slots[i] = q;
      size[i] = want;
      tag[i] = (unsigned char)(round & 0xff);
      memset(q, tag[i], want);
    }
  }
  for (int i = 0; i < STRESS_SLOTS; ++i) {
    free(slots[i]);
  }
  Check(!corrupt, "malloc stress integrity");
  char* big = malloc(8 * 1024 * 1024);
  Check(big != NULL, "malloc 8MiB");
  if (big != NULL) {
    memset(big, 1, 8 * 1024 * 1024);
    free(big);
  }
  char* z = calloc(100, 8);
  int zero = z != NULL;
  for (int i = 0; zero && i < 800; ++i) {
    zero &= z[i] == 0;
  }
  Check(zero, "calloc zeroed");
  free(z);
  Check(malloc(1ul << 40) == NULL && errno == ENOMEM, "malloc too large");

  enum { MANY = 100000 };
  void** many = malloc(MANY * sizeof(void*));
  const clock_t start = clock();
  int all = many != NULL;
  for (int i = 0; all && i < MANY; ++i) {
    many[i] = malloc(16 + i % 48);
    all &= many[i] != NULL;
  }
  for (int i = 0; all && i < MANY; ++i) {
    free(many[i]);
  }
  Check(all, "malloc many small blocks");
  Check(clock() - start < 2000, "malloc many small blocks is fast");
  free(many);
}

static void TestFile(void) {
  const char* path = "/libctest.tmp";
  FILE* f = fopen(path, "w");
  if (f == NULL) {
    printf("FAIL fopen w: %s\n", strerror(errno));
    ++failures;
    return;
  }
  fprintf(f, "line %d\n", 1);
  fputs("second\n", f);
  for (int i = 0; i < 300; ++i) {
    fputc('a' + i % 26, f);
  }
  fputc('\n', f);
  Check(ftell(f) == 7 + 7 + 301, "ftell write");
  Check(fclose(f) == 0, "fclose");
  struct stat st;
  Check(stat(path, &st) == 0 && st.st_size == 315 && S_ISREG(st.st_mode),
        "stat size");
  f = fopen(path, "r");
  char line[512];
  Check(f != NULL && fgets(line, sizeof(line), f) != NULL, "fgets");
  CheckStr(line, "line 1\n", "fgets first line");
  Check(ftell(f) == 7, "ftell read");
  Check(fgetc(f) == 's' && ungetc('S', f) == 'S' && fgetc(f) == 'S',
        "fgetc/ungetc");
  Check(fseek(f, -2, SEEK_END) == 0 && fgetc(f) == 'n', "fseek end");
  fseek(f, 0, SEEK_SET);
  char all[400];
  const size_t got = fread(all, 1, sizeof(all), f);
  Check(got == 315 && feof(f), "fread to eof");
  Check(fgetc(f) == EOF, "fgetc eof");
  fclose(f);
  f = fopen(path, "a");
  fputs("tail\n", f);
  fclose(f);
  f = fopen(path, "r+");
  fseek(f, 0, SEEK_END);
  Check(ftell(f) == 320, "append size");
  fseek(f, 0, SEEK_SET);
  fputs("LINE", f);
  fseek(f, 0, SEEK_SET);
  fgets(line, sizeof(line), f);
  CheckStr(line, "LINE 1\n", "r+ overwrite");
  fclose(f);
  Check(fopen("/nonexistent/x", "r") == NULL && errno == ENOENT, "fopen enoent");
  Check(unlink(path) == 0 && stat(path, &st) != 0, "unlink");
}

static jmp_buf env;

static void JumpBack(int depth) {
  if (depth == 0) {
    longjmp(env, 7);
  }
  JumpBack(depth - 1);
}

static void TestSetjmp(void) {
  volatile int stage = 0;
  const int r = setjmp(env);
  if (r == 0) {
    stage = 1;
    JumpBack(5);
    stage = 99;
  }
  Check(r == 7 && stage == 1, "setjmp/longjmp");
  const int zero = setjmp(env);
  if (zero == 0) {
    longjmp(env, 0);
  }
  Check(zero == 1, "longjmp 0 becomes 1");
}

static void TestTime(void) {
  const time_t t = 1766246400;
  const struct tm* tm = gmtime(&t);
  Check(tm->tm_year == 125 && tm->tm_mon == 11 && tm->tm_mday == 20 &&
            tm->tm_hour == 16 && tm->tm_wday == 6 && tm->tm_yday == 353,
        "gmtime");
  Check(time(NULL) > 1700000000, "time");
}

int main(void) {
  TestString();
  TestNumbers();
  TestSort();
  TestPrintf();
  TestMalloc();
  TestFile();
  TestSetjmp();
  TestTime();
  if (failures == 0) {
    printf("libc ok\n");
  }
  return failures;
}
