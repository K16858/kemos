#pragma once

#include <stdarg.h>
#include <stddef.h>

#include "syscall_numbers.h"

#define EOF (-1)
#define BUFSIZ 1024

typedef struct FILE FILE;

extern FILE* stdin;
extern FILE* stdout;
extern FILE* stderr;

FILE* fopen(const char* path, const char* mode);
FILE* fdopen(int fd, const char* mode);
int fclose(FILE* f);
int fflush(FILE* f);
size_t fread(void* buf, size_t size, size_t count, FILE* f);
size_t fwrite(const void* buf, size_t size, size_t count, FILE* f);
int fgetc(FILE* f);
int getc(FILE* f);
int getchar(void);
int ungetc(int c, FILE* f);
char* fgets(char* buf, int n, FILE* f);
int fputc(int c, FILE* f);
int putc(int c, FILE* f);
int putchar(int c);
int fputs(const char* s, FILE* f);
int puts(const char* s);
int fseek(FILE* f, long offset, int whence);
long ftell(FILE* f);
void rewind(FILE* f);
int feof(FILE* f);
int ferror(FILE* f);
void clearerr(FILE* f);
int fileno(FILE* f);
int remove(const char* path);

int printf(const char* format, ...) __attribute__((format(printf, 1, 2)));
int fprintf(FILE* f, const char* format, ...)
    __attribute__((format(printf, 2, 3)));
int sprintf(char* out, const char* format, ...)
    __attribute__((format(printf, 2, 3)));
int snprintf(char* out, size_t size, const char* format, ...)
    __attribute__((format(printf, 3, 4)));
int vprintf(const char* format, va_list args);
int vfprintf(FILE* f, const char* format, va_list args);
int vsprintf(char* out, const char* format, va_list args);
int vsnprintf(char* out, size_t size, const char* format, va_list args);
