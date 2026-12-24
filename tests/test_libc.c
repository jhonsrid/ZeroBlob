// SPDX-License-Identifier: GPL-2.0-only
/* src/vpu/libc.c against this computer's own C library. */
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "heap.h"

void *fw_memmove(void *, const void *, size_t);
int fw_memcmp(const void *, const void *, size_t);
void *fw_memchr(const void *, int, size_t);
size_t fw_strnlen(const char *, size_t), fw_strcspn(const char *, const char *);
int fw_strncmp(const char *, const char *, size_t), fw_strcmp(const char *, const char *);
char *fw_strcpy(char *, const char *), *fw_strncpy(char *, const char *, size_t);
char *fw_strchr(const char *, int), *fw_strrchr(const char *, int), *fw_strstr(const char *, const char *);
unsigned long long fw_strtoull(const char *, char **, int);
int fw_snprintf(char *, size_t, const char *, ...);
void *fw_malloc(size_t), *fw_calloc(size_t, size_t), *fw_realloc(void *, size_t);

void fw_log(const char *fmt, ...) { (void)fmt; }
void fail_at(int a, unsigned b, unsigned c) { (void)a; (void)b; (void)c; abort(); }

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("libc: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static int sign(int v) { return (v > 0) - (v < 0); }

int main(void)
{
    static uint64_t space[3][32];
    uint8_t *a = (uint8_t *)space[0], *b = (uint8_t *)space[1];
    srand(1);
    for (int i = 0; i < 200000; i++) {
        for (int j = 0; j < 256; j++)
            a[j] = b[j] = (uint8_t)rand();
        size_t n = (size_t)rand() % 100, to = (size_t)rand() % 150, from = (size_t)rand() % 150;
        if (i & 1)
            to &= ~3u, from &= ~3u;
        CHECK(fw_memmove(a + to, a + from, n) == a + to);
        memmove(b + to, b + from, n);
        CHECK(!memcmp(a, b, 256));
    }
    static const char *const texts[] = {
        "", "a", "ab", "b", "abc=def,ghi", "serial@7e215040", "/soc/serial@7e215040", "\xff", "a\xff", "@", ",,", "=",
    };
    const int count = sizeof texts / sizeof texts[0];
    for (int i = 0; i < count; i++)
        for (int j = 0; j < count; j++) {
            const char *s = texts[i], *t = texts[j];
            char x[40], y[40];
            CHECK(sign(fw_strcmp(s, t)) == sign(strcmp(s, t)));
            CHECK(fw_strstr(s, t) == strstr(s, t));
            CHECK(fw_strcspn(s, t) == strcspn(s, t));
            CHECK(fw_strchr(s, t[0]) == strchr(s, t[0]));
            CHECK(fw_strrchr(s, t[0]) == strrchr(s, t[0]));
            for (size_t n = 0; n < 24; n++) {
                CHECK(sign(fw_strncmp(s, t, n)) == sign(strncmp(s, t, n)));
                CHECK(fw_strnlen(s, n) == strnlen(s, n));
                memset(x, 1, sizeof x), memset(y, 1, sizeof y);
                fw_strncpy(x, s, n), strncpy(y, s, n);
                CHECK(!memcmp(x, y, sizeof x));
            }
            size_t least = strlen(s) < strlen(t) ? strlen(s) : strlen(t);
            CHECK(sign(fw_memcmp(s, t, least)) == sign(memcmp(s, t, least)));
            CHECK(fw_memchr(s, t[0], strlen(s) + 1) == memchr(s, t[0], strlen(s) + 1));
            fw_strcpy(x, s);
            CHECK(!strcmp(x, s));
        }
    static const char *const numbers[] = {
        "0", "1", "-1", "+5", " 12z", "0x1F", "0x", "0xg", "010", "08", "z", "", "-", "4294967295",
        "0xFFFFFFFFFFFFFFFF", "400000 ", "on", "0X1c",
    };
    for (unsigned i = 0; i < sizeof numbers / sizeof numbers[0]; i++)
        for (int base = 0; base <= 16; base += base ? 6 : 10) {
            char *x, *y;
            CHECK(fw_strtoull(numbers[i], &x, base) == strtoull(numbers[i], &y, base));
            CHECK(x == y);
        }
/* Too short, on purpose. */
#define SAME(size, ...) do { char x[64] = "??", y[64] = "??"; int n = fw_snprintf(x, size, __VA_ARGS__); \
        CHECK(n == snprintf(y, size, __VA_ARGS__)); CHECK(!strcmp(x, y)); } while (0)
    for (int size = 0; size < 64; size += 7) {
        SAME(size, "%s and %.*s!", "one", 2, "two");
        SAME(size, "fragment@%u:%d %d", 4000000000u, -1, INT_MIN);
        SAME(size, "%x %08x %08X %3d %03d %c%%", 0xBEEFu, 0xCAFEu, 0xCAFEu, -4, -4, 'c');
        SAME(size, "%016x|%.*s|%5s", 0x1234u, 9, "abc", "de");
    }

    static uint64_t heap[128];
    heap_init(heap, sizeof heap);
    uint8_t *p = fw_malloc(5), *q = fw_calloc(3, 5);
    CHECK(p && q && !((uintptr_t)p & 7) && !((uintptr_t)q & 7) && q >= p + 5);
    memcpy(p, "1234", 5);
    p = fw_realloc(p, 100);
    CHECK(p && !strcmp((char *)p, "1234"));
    CHECK(!fw_malloc(1000) && !fw_malloc(0xFFFFFFFF) && !fw_calloc(0x10000, 0x10000));
    uint32_t mark = heap_mark();
    CHECK(fw_malloc(500) && !fw_malloc(500));
    heap_release(mark);
    CHECK(fw_malloc(500));
    printf("libc: %u things right\n", checks);
    return 0;
}
