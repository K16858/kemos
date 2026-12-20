#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { READABLE = 1, WRITABLE = 2, AT_EOF = 4, FAILED = 8, LINE_BUFFERED = 16 };

struct FILE {
  int fd;
  int flags;
  char* buf;
  size_t bufsize;
  size_t rpos;
  size_t rlen;
  size_t wlen;
  struct FILE* next;
};

static char stdin_buf[BUFSIZ];
static char stdout_buf[BUFSIZ];
static struct FILE stderr_file = {2, WRITABLE, NULL, 0, 0, 0, 0, NULL};
static struct FILE stdout_file = {1,    WRITABLE | LINE_BUFFERED,
                                  stdout_buf, BUFSIZ, 0, 0, 0, &stderr_file};
static struct FILE stdin_file = {0,   READABLE, stdin_buf, BUFSIZ,
                                 0,   0,        0,         &stdout_file};
static struct FILE* open_files = &stdin_file;

FILE* stdin = &stdin_file;
FILE* stdout = &stdout_file;
FILE* stderr = &stderr_file;

static int FlushWrite(FILE* f) {
  size_t done = 0;
  while (done < f->wlen) {
    const ssize_t n = write(f->fd, f->buf + done, f->wlen - done);
    if (n <= 0) {
      f->flags |= FAILED;
      f->wlen = 0;
      return EOF;
    }
    done += (size_t)n;
  }
  f->wlen = 0;
  return 0;
}

// 読み込み済みで未消費の分を捨て、ファイル位置をその手前へ戻す
static void DropRead(FILE* f) {
  if (f->rlen > f->rpos) {
    lseek(f->fd, -(off_t)(f->rlen - f->rpos), SEEK_CUR);
  }
  f->rpos = f->rlen = 0;
}

int fflush(FILE* f) {
  if (f == NULL) {
    int result = 0;
    for (FILE* it = open_files; it != NULL; it = it->next) {
      if (it->wlen > 0 && FlushWrite(it) != 0) {
        result = EOF;
      }
    }
    return result;
  }
  return f->wlen > 0 ? FlushWrite(f) : 0;
}

static int Fill(FILE* f) {
  if (!(f->flags & READABLE)) {
    errno = EBADF;
    f->flags |= FAILED;
    return EOF;
  }
  if (f->wlen > 0 && FlushWrite(f) != 0) {
    return EOF;
  }
  if (f == stdin) {
    fflush(stdout);
  }
  const ssize_t n = read(f->fd, f->buf, f->bufsize);
  if (n < 0) {
    f->flags |= FAILED;
    return EOF;
  }
  if (n == 0) {
    f->flags |= AT_EOF;
    return EOF;
  }
  f->rpos = 0;
  f->rlen = (size_t)n;
  return 0;
}

int fgetc(FILE* f) {
  if (f->rpos == f->rlen && Fill(f) == EOF) {
    return EOF;
  }
  return (unsigned char)f->buf[f->rpos++];
}

int getc(FILE* f) { return fgetc(f); }

int getchar(void) { return fgetc(stdin); }

int ungetc(int c, FILE* f) {
  if (c == EOF) {
    return EOF;
  }
  if (f->rpos == 0 && f->rlen == 0) {
    f->rlen = 1;
  } else if (f->rpos == 0) {
    return EOF;
  }
  f->buf[--f->rpos] = (char)c;
  f->flags &= ~AT_EOF;
  return (unsigned char)c;
}

int fputc(int c, FILE* f) {
  if (!(f->flags & WRITABLE)) {
    errno = EBADF;
    f->flags |= FAILED;
    return EOF;
  }
  DropRead(f);
  if (f->bufsize == 0) {
    const char ch = (char)c;
    if (write(f->fd, &ch, 1) != 1) {
      f->flags |= FAILED;
      return EOF;
    }
    return (unsigned char)c;
  }
  f->buf[f->wlen++] = (char)c;
  if (f->wlen == f->bufsize || (c == '\n' && (f->flags & LINE_BUFFERED))) {
    if (FlushWrite(f) != 0) {
      return EOF;
    }
  }
  return (unsigned char)c;
}

int putc(int c, FILE* f) { return fputc(c, f); }

int putchar(int c) { return fputc(c, stdout); }

size_t fread(void* buf, size_t size, size_t count, FILE* f) {
  char* out = buf;
  const size_t total = size * count;
  size_t done = 0;
  while (done < total) {
    if (f->rpos == f->rlen && Fill(f) == EOF) {
      break;
    }
    size_t n = f->rlen - f->rpos;
    if (n > total - done) {
      n = total - done;
    }
    memcpy(out + done, f->buf + f->rpos, n);
    f->rpos += n;
    done += n;
  }
  return size != 0 ? done / size : 0;
}

size_t fwrite(const void* buf, size_t size, size_t count, FILE* f) {
  const char* in = buf;
  const size_t total = size * count;
  for (size_t i = 0; i < total; ++i) {
    if (fputc(in[i], f) == EOF) {
      return size != 0 ? i / size : 0;
    }
  }
  return count;
}

char* fgets(char* buf, int n, FILE* f) {
  int i = 0;
  while (i < n - 1) {
    const int c = fgetc(f);
    if (c == EOF) {
      break;
    }
    buf[i++] = (char)c;
    if (c == '\n') {
      break;
    }
  }
  if (i == 0) {
    return NULL;
  }
  buf[i] = '\0';
  return buf;
}

int fputs(const char* s, FILE* f) {
  for (; *s != '\0'; ++s) {
    if (fputc(*s, f) == EOF) {
      return EOF;
    }
  }
  return 0;
}

int puts(const char* s) {
  return fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF ? EOF : 0;
}

int fseek(FILE* f, long offset, int whence) {
  if (f->wlen > 0 && FlushWrite(f) != 0) {
    return -1;
  }
  if (whence == SEEK_CUR) {
    offset -= (long)(f->rlen - f->rpos);
  }
  f->rpos = f->rlen = 0;
  if (lseek(f->fd, offset, whence) < 0) {
    return -1;
  }
  f->flags &= ~AT_EOF;
  return 0;
}

long ftell(FILE* f) {
  const off_t pos = lseek(f->fd, 0, SEEK_CUR);
  return pos < 0 ? -1 : pos - (long)(f->rlen - f->rpos) + (long)f->wlen;
}

void rewind(FILE* f) {
  fseek(f, 0, SEEK_SET);
  f->flags &= ~FAILED;
}

int feof(FILE* f) { return (f->flags & AT_EOF) != 0; }

int ferror(FILE* f) { return (f->flags & FAILED) != 0; }

void clearerr(FILE* f) { f->flags &= ~(AT_EOF | FAILED); }

int fileno(FILE* f) { return f->fd; }

FILE* fdopen(int fd, const char* mode) {
  int flags = 0;
  switch (mode[0]) {
    case 'r':
      flags = READABLE;
      break;
    case 'w':
    case 'a':
      flags = WRITABLE;
      break;
    default:
      errno = EINVAL;
      return NULL;
  }
  if (strchr(mode, '+') != NULL) {
    flags = READABLE | WRITABLE;
  }
  FILE* f = malloc(sizeof(FILE) + BUFSIZ);
  if (f == NULL) {
    return NULL;
  }
  *f = (FILE){fd, flags, (char*)(f + 1), BUFSIZ, 0, 0, 0, open_files};
  open_files = f;
  return f;
}

FILE* fopen(const char* path, const char* mode) {
  int flags;
  switch (mode[0]) {
    case 'r':
      flags = O_RDONLY;
      break;
    case 'w':
      flags = O_WRONLY | O_CREAT | O_TRUNC;
      break;
    case 'a':
      flags = O_WRONLY | O_CREAT | O_APPEND;
      break;
    default:
      errno = EINVAL;
      return NULL;
  }
  if (strchr(mode, '+') != NULL) {
    flags = (flags & ~3) | O_RDWR;
  }
  const int fd = open(path, flags);
  if (fd < 0) {
    return NULL;
  }
  FILE* f = fdopen(fd, mode);
  if (f == NULL) {
    close(fd);
  }
  return f;
}

int fclose(FILE* f) {
  int result = fflush(f);
  if (close(f->fd) != 0) {
    result = EOF;
  }
  for (FILE** it = &open_files; *it != NULL; it = &(*it)->next) {
    if (*it == f) {
      *it = f->next;
      break;
    }
  }
  if (f->buf == (char*)(f + 1)) {
    free(f);
  }
  return result;
}

int remove(const char* path) { return unlink(path); }
