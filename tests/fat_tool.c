// SPDX-License-Identifier: GPL-2.0-only
/* src/vpu/fat.c on a disk image: fat_tool IMAGE PATH... prints each file's size and a hash of it,
 * or "none". See test_fat.py. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fat.h"
#include "hw.h"
#include "sd.h"

static FILE *image;
static unsigned commands;

void fw_log(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}

bool sd_read(uint32_t block, uint32_t count, uint32_t *to)
{
    commands++;
    return !fseeko(image, (off_t)block * SD_BLOCK, SEEK_SET) &&
           fread(to, SD_BLOCK, count, image) == count;
}

int main(int argc, char **argv)
{
    const uint32_t max = 64u << 20;
    uint32_t *to = malloc(max + 4);
    if (argc < 2 || !to || !(image = fopen(argv[1], "rb")) || !fat_init())
        return 1;
    for (int i = 2; i < argc; i++) {
        struct fat_file f;
        if (!fat_open(argv[i], &f)) {
            puts("none");
            continue;
        }
        commands = 0;
        uint32_t size = fat_read(&f, to, max);
        uint64_t hash = 0xCBF29CE484222325u;            /* FNV-1a */
        for (uint32_t b = 0; b < size; b++)
            hash = (hash ^ ((uint8_t *)to)[b]) * 0x100000001B3u;
        printf("%u %016llx %u\n", size, (unsigned long long)hash, commands);
    }
    return 0;
}
