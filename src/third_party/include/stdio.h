// SPDX-License-Identifier: GPL-2.0-only
/* Only what src/third_party needs. See src/vpu/libc.c. The only files are those in memory. */
#ifndef STDIO_H
#define STDIO_H
#include <stdarg.h>
#include <stddef.h>
typedef struct file FILE;
#define SEEK_SET 0
#define SEEK_END 2
#define stderr ((FILE *)0)
FILE *fmemopen(void *data, size_t size, const char *mode);
FILE *fopen(const char *name, const char *mode);                /* always fails */
size_t fread(void *to, size_t size, size_t count, FILE *f);
size_t fwrite(const void *from, size_t size, size_t count, FILE *f);    /* the same */
int fseek(FILE *f, long offset, int from);
long ftell(FILE *f);
int fclose(FILE *f);
int fprintf(FILE *f, const char *fmt, ...);                     /* does nothing */
int vfprintf(FILE *f, const char *fmt, va_list a);
int snprintf(char *to, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char *to, size_t size, const char *fmt, va_list a);
int sprintf(char *to, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#endif
