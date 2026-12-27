// SPDX-License-Identifier: GPL-2.0-only
/*
 * What our firmware does with a card, on this computer: boot_tool IMAGE [TREE]. It reads
 * config.txt and loads the files, then prints what it did, and writes the device tree to TREE. See
 * test_boot.py and test_tree.py.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arm.h"
#include "boot.h"
#include "cache.h"
#include "chip.h"
#include "config.h"
#include "display.h"
#include "edid.h"
#include "fat.h"
#include "gpio.h"
#include "heap.h"
#include "hw.h"
#include "led.h"
#include "hdmi.h"
#include "screen.h"
#include "sd.h"
#include "sdram.h"
#include "tree.h"

static FILE *image;
static uint8_t *ram;
static uint32_t pins_function[6];

void fw_log(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}
uint32_t reg_read(uint32_t r)
{
    return r >= 0x7E200000 && r < 0x7E200018 ? pins_function[(r - 0x7E200000) / 4] : 0;
}
void reg_write(uint32_t r, uint32_t v)
{
    if (r >= 0x7E200000 && r < 0x7E200018)
        pins_function[(r - 0x7E200000) / 4] = v;
    if (r >= 0x7E200000 && r < 0x7E2000A0 && v)
        printf("write %02x %08x\n", r & 0xFF, v);
}
uint32_t now_us(void) { static uint32_t t; return t++; }
void wait_us(uint32_t us) { (void)us; }

bool sd_read(uint32_t block, uint32_t count, uint32_t *to)
{
    if ((uint8_t *)to >= ram && (uint8_t *)to < ram + RAM_SIZE &&
        (uint8_t *)to + count * SD_BLOCK > ram + boot.arm_size && boot.arm_size) {
        fprintf(stderr, "a read past the end of the ARM's RAM\n");
        abort();
    }
    return !fseeko(image, (off_t)block * SD_BLOCK, SEEK_SET) &&
           fread(to, SD_BLOCK, count, image) == count;
}
void *arm_memory(uint32_t address) { return ram + address; }
void *boot_work_memory(uint32_t address) { return ram + address; }
bool cache_flush(void) { return true; }
void fail(enum failure why) { fprintf(stderr, "fail %d\n", why); abort(); }
void fail_at(enum failure why, unsigned a, unsigned b) { fprintf(stderr, "fail %d %u %u\n", why, a, b); abort(); }
uint32_t chip_serial(void) { return 0x12345678; }
bool chip_fault(uint32_t *why) { (void)why; return false; }
uint32_t chip_revision(void) { return 0x900093; }
uint32_t chip_revision_more(void) { return 0; }
#ifndef OWN_LIBC                            /* this computer's malloc finds more mistakes */
void heap_init(void *start, uint32_t size) { (void)start; (void)size; }
uint32_t heap_mark(void) { return 0; }
void heap_release(uint32_t mark) { (void)mark; }
#endif

struct hdmi_format hdmi_format;
void screen_want(const struct screen_wants *w) { (void)w; }
unsigned edid_check(const uint8_t *e, uint32_t length) { (void)e; return length >= 128; }

static uint32_t otp(uint32_t row) { return row == 1 ? 6 : 0; }
static bool pin(uint32_t p) { return p == 4; }
static const char *screen(void) { return "DEL-DELL_U2422H"; }

static uint64_t hash(uint32_t at, uint32_t size)
{
    uint64_t h = 0xCBF29CE484222325u;
    for (uint32_t i = 0; i < size; i++)
        h = (h ^ ram[at + i]) * 0x100000001B3u;
    return h;
}

int main(int argc, char **argv)
{
    if (argc < 2 || !(image = fopen(argv[1], "rb")) || !(ram = calloc(1, RAM_SIZE)) || !fat_init())
        return 1;
    const struct config_board board = {
        .serial = 0x12345678, .type = 9, .partition = 2, .boot_partition = fat_partition(),
        .customer_otp = otp, .pin = pin, .screen_name = screen, .file = boot_text_file,
    };
    boot_configure(&board);
    display_configure();
    printf("config %d\narm %u\ngpu %08x\n", boot_has_config(), boot.arm_size >> 20, boot.gpu_start);
    const char *t;
    for (uint32_t at = 0; (t = config_each("gpio", &at)); )
        printf("gpio %d\n", gpio_option(t));
    for (uint32_t at = 0; (t = config_each("test", &at)); )
        printf("test %s\n", t);
    bool ok = boot_load();
    printf("loaded %d\n", ok);
    if (ok) {
        printf("kernel %08x %u %016llx\n", boot.kernel, boot.kernel_size,
               (unsigned long long)hash(boot.kernel, boot.kernel_size));
        printf("initrd %08x %u %016llx\n", boot.initrd, boot.initrd_size,
               (unsigned long long)hash(boot.initrd, boot.initrd_size));
        printf("tree %08x %u\n", boot.tree, boot.tree_size);
        if (boot.tree)
            printf("screen %d\n", tree_screen(boot.tree, 0x1F000000, 1920, 1080, 7680, 32));
        if (argc > 2) {
            FILE *f = fopen(argv[2], "wb");
            if (!f || fwrite(ram + boot.tree, 1, boot.tree_size, f) != boot.tree_size || fclose(f))
                return 1;
        }
        printf("stub %d\ntags %d\ncmdline %s\n", boot.stub, boot.tags, boot.command_line);
    }
    config_log_unused();
    return 0;
}
