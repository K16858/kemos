#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "ulib.h"

static int Expect(const char* what, long got, long want) {
  const int err = got == -1 ? errno : (int)got;
  if (err == want) {
    return 0;
  }
  printf("%s: got %d, want %ld\n", what, err, want);
  return 1;
}

int main(void) {
  char buf[8];
  int bad = 0;
  bad += Expect("read bad fd", read(99, buf, sizeof(buf)), EBADF);
  bad += Expect("close bad fd", close(7), EBADF);
  bad += Expect("write bad ptr", write(1, (const void*)8, 4), EFAULT);
  bad += Expect("open bad ptr", open((const char*)8, O_RDONLY), EFAULT);
  bad += Expect("open bad flags", -syscall3(SYS_OPEN, (long)"/x", 0x80, 0), EINVAL);
  bad += Expect("wait unknown", -wait(9999), ECHILD);
  if (bad == 0) {
    printf("errno ok\n");
  }
  return bad;
}
