// SPDX-License-Identifier: GPL-2.0-only
/* The little of the C library that src/third_party needs. tests/test_libc.c compares it with a
 * real one. memcpy and memset are in runtime.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <limits.h>
#include "heap.h"
#include "hw.h"
#include "led.h"

/* --- memory --- */

/* A device tree is one block, and adding to it moves all the rest: so, by words if possible.
 * This processor can't do that if they aren't aligned. */
void *memmove(void *to, const void *from, size_t n)
{
    volatile uint8_t *t = to;
    const volatile uint8_t *f = from;
    bool words = !(((uintptr_t)t | (uintptr_t)f) & 3);
    if ((uintptr_t)t < (uintptr_t)f) {
        for (; words && n >= 4; n -= 4, t += 4, f += 4)
            *(volatile uint32_t *)t = *(const volatile uint32_t *)f;
        while (n--)
            *t++ = *f++;
    } else if (t != f) {
        for (; n && (!words || n & 3); n--)
            t[n - 1] = f[n - 1];
        for (; n; n -= 4)
            *(volatile uint32_t *)(t + n - 4) = *(const volatile uint32_t *)(f + n - 4);
    }
    return to;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    for (const uint8_t *p = s; n; n--, p++)
        if (*p == (uint8_t)c)
            return (void *)(uintptr_t)p;
    return 0;
}

static uint8_t *heap;
static uint32_t heap_size, heap_used;

void heap_init(void *start, uint32_t size)
{
    heap = start;
    heap_size = size;
    heap_used = 0;
}
uint32_t heap_mark(void) { return heap_used; }
void heap_release(uint32_t mark) { heap_used = mark; }

/* The size is kept before each, for realloc. */
void *malloc(size_t n)
{
    if (n > heap_size - heap_used || heap_size - heap_used - n < 16)
        return 0;
    uint8_t *p = heap + heap_used;
    *(uint32_t *)p = n;
    heap_used += 8 + ((n + 7) & ~7u);
    return p + 8;
}

void *calloc(size_t count, size_t size)
{
    if (size && count > UINT_MAX / size)
        return 0;
    void *p = malloc(count * size);
    return p ? memset(p, 0, count * size) : 0;
}

void free(void *p) { (void)p; }

void *realloc(void *p, size_t n)
{
    void *to = malloc(n);
    if (to && p) {
        uint32_t old = ((uint32_t *)p)[-2];
        memcpy(to, p, old < n ? old : n);
    }
    return to;
}

/* --- text --- */

size_t strnlen(const char *s, size_t n)
{
    size_t i = 0;
    while (i < n && s[i])
        i++;
    return i;
}
size_t strlen(const char *s) { return strnlen(s, UINT_MAX); }

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++)
        if (*a != *b || !*a)
            return (uint8_t)*a - (uint8_t)*b;
    return 0;
}
int strcmp(const char *a, const char *b) { return strncmp(a, b, UINT_MAX); }

char *strcpy(char *restrict to, const char *restrict from) { return memcpy(to, from, strlen(from) + 1); }

char *strncpy(char *restrict to, const char *restrict from, size_t n)
{
    size_t length = strnlen(from, n);
    memcpy(to, from, length);
    memset(to + length, 0, n - length);
    return to;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)(uintptr_t)s;
        if (!*s)
            return 0;
    }
}

char *strrchr(const char *s, int c)
{
    const char *last = 0;
    for (;; s++) {
        if (*s == (char)c)
            last = s;
        if (!*s)
            return (char *)(uintptr_t)last;
    }
}

char *strstr(const char *s, const char *what)
{
    size_t length = strlen(what);
    for (;; s++) {
        if (!strncmp(s, what, length))
            return (char *)(uintptr_t)s;
        if (!*s)
            return 0;
    }
}

size_t strcspn(const char *s, const char *stop)
{
    size_t n = 0;
    while (s[n] && !strchr(stop, s[n]))
        n++;
    return n;
}

/* --- numbers --- */

static unsigned digit(char c)
{
    return c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'z' ? (unsigned)(c - 'a') + 10 :
           c >= 'A' && c <= 'Z' ? (unsigned)(c - 'A') + 10 : 99;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    const char *p = s;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
        p++;
    bool negative = *p == '-';
    if (*p == '-' || *p == '+')
        p++;
    if ((!base || base == 16) && *p == '0' && (p[1] | 32) == 'x' && digit(p[2]) < 16) {
        p += 2;
        base = 16;
    }
    if (!base)
        base = *p == '0' ? 8 : 10;
    unsigned long long v = 0;
    const char *first = p;
    for (; digit(*p) < (unsigned)base; p++)
        v = v * (unsigned)base + digit(*p);
    if (end)
        *end = (char *)(uintptr_t)(p == first ? s : p);
    return negative ? -v : v;
}
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long strtol(const char *s, char **end, int base) { return (long)strtoull(s, end, base); }

/* %s %.*s %d %u %x %X %c %%, with a width, padded with spaces or zeros. */
int vsnprintf(char *to, size_t size, const char *fmt, va_list a)
{
    size_t n = 0;
#define PUT(ch) do { char put = (ch); if (n + 1 < size) to[n] = put; n++; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            PUT(*fmt);
            continue;
        }
        char pad = ' ', digits[12];
        size_t width = 0, most = UINT_MAX, length = 0;
        const char *text = digits;
        if (*++fmt == '0')
            pad = *fmt++;
        for (; *fmt >= '0' && *fmt <= '9'; fmt++)
            width = width * 10 + (size_t)(*fmt - '0');
        if (*fmt == '.' && fmt[1] == '*') {
            most = (size_t)va_arg(a, int);
            fmt += 2;
        }
        while (*fmt == 'l')                 /* the same size, here */
            fmt++;
        bool negative = false;
        switch (*fmt) {
        case 's':
            text = va_arg(a, const char *);
            length = strnlen(text, most);
            break;
        case 'd':
        case 'u':
        case 'x':
        case 'X': {
            uint32_t v = va_arg(a, uint32_t), base = (*fmt | 32) == 'x' ? 16 : 10;
            const char *all_digits = *fmt == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            negative = *fmt == 'd' && (int32_t)v < 0;
            if (negative)
                v = -v;
            char *p = digits + sizeof digits;
            do {
                *--p = all_digits[v % base];
                v /= base;
            } while (v);
            text = p;
            length = (size_t)(digits + sizeof digits - p);
            break;
        }
        case 'c':
            digits[0] = (char)va_arg(a, int);
            length = 1;
            break;
        default:
            digits[0] = *fmt;
            length = 1;
        }
        size_t all = length + negative;
        if (negative && pad == '0')
            PUT('-');
        for (; all < width; all++)
            PUT(pad);
        if (negative && pad == ' ')
            PUT('-');
        for (size_t i = 0; i < length; i++)
            PUT(text[i]);
        if (!*fmt)
            break;
    }
    if (size)
        to[n < size ? n : size - 1] = 0;
    return (int)n;
#undef PUT
}

int snprintf(char *to, size_t size, const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(to, size, fmt, a);
    va_end(a);
    return n;
}

int sprintf(char *to, const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(to, INT_MAX, fmt, a);
    va_end(a);
    return n;
}

/* --- files --- */

struct file {
    uint8_t *data;
    size_t size, at;
};

FILE *fmemopen(void *data, size_t size, const char *mode)
{
    (void)mode;
    FILE *f = malloc(sizeof *f);
    if (f)
        *f = (FILE){ data, size, 0 };
    return f;
}

size_t fread(void *to, size_t size, size_t count, FILE *f)
{
    size_t n = size * count;
    if (n > f->size - f->at)
        n = f->size - f->at;
    memcpy(to, f->data + f->at, n);
    f->at += n;
    return size ? n / size : 0;
}

int fseek(FILE *f, long offset, int from)
{
    f->at = (from == SEEK_END ? f->size : 0) + (size_t)offset;
    return 0;
}
long ftell(FILE *f) { return (long)f->at; }
int fclose(FILE *f) { (void)f; return 0; }
FILE *fopen(const char *name, const char *mode) { (void)name; (void)mode; return 0; }
size_t fwrite(const void *from, size_t size, size_t count, FILE *f)
{
    (void)from; (void)size; (void)count; (void)f;
    return 0;
}
int fprintf(FILE *f, const char *fmt, ...) { (void)f; (void)fmt; return 0; }
int vfprintf(FILE *f, const char *fmt, va_list a) { (void)f; (void)fmt; (void)a; return 0; }

void assert_failed(const char *what)
{
    fw_log("assert: %s\n", what);
    fail_at(FAIL_EXCEPTION, 5, 1);
}
