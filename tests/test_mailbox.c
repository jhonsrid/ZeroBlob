// SPDX-License-Identifier: GPL-2.0-only
/*
 * src/vpu/mailbox.c and screen.c: the requests that Linux and RPIZeroMonitor make. Then, if they're
 * given to it, those that tools/capture-reference.py made to Broadcom's firmware: nothing that it
 * answered is refused, and the answers are the same where they should be.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hw.h"

static uint32_t framebuffer[4u << 20];
#define RAM_POINTER(view, address) (&framebuffer[((address) - boot.gpu_start) / 4])
#include "../src/vpu/mailbox.c"
#include "../src/vpu/screen.c"
#include "../src/vpu/power.h"

struct boot boot;
uint32_t arm_ram = ARM_RAM, arm_measured_hz = 700001234;
unsigned progress;
static uint32_t speed = 1000000000;
static bool sensor = true, logging;
static unsigned logged;
#define CHECK_LATER(x) do { if (!(x)) { printf("mailbox: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static struct surface shown;
static const struct video_mode hd = { .name = "1080p", .width = 1920, .height = 1080, .pixel_khz = 148500 };

void fw_log(const char *fmt, ...)
{
    va_list a;
    logged++;
    va_start(a, fmt);
    if (logging)
        vprintf(fmt, a);
    va_end(a);
}
uint32_t reg_read(uint32_t r) { return r == 0x7E003004 ? 5 : 0; }
void reg_write(uint32_t r, uint32_t v) { (void)r; (void)v; }
uint32_t now_us(void) { static uint32_t t; return t += 100; }
void wait_us(uint32_t us) { (void)us; }
uint32_t chip_serial(void) { return 0x12345678; }
uint32_t chip_revision(void) { return 0x900093; }
uint32_t chip_customer_otp(uint32_t row) { return row + 100; }
uint32_t core_hz = 250000000;
uint32_t edid_most_khz;
uint32_t v3d_hz(void) { return 250000000; }
uint32_t arm_hz(void) { return speed; }
uint32_t speed_least(void) { return 700000000; }
uint32_t speed_most(void) { return 1000000000; }
void speed_request(uint32_t hz) { speed = hz < 700000000 ? 700000000 : hz > 1000000000 ? 1000000000 : hz; }
bool speed_is_turbo(void) { return speed > 700000000; }
uint32_t speed_hot(void) { return 85000; }
uint32_t speed_flags(void) { return 0; }
uint32_t voltage_now(void) { return speed_is_turbo() ? 1350000 : 1200000; }
uint32_t voltage_least(void) { return 1200000; }
uint32_t voltage_most(void) { return 1350000; }
bool temperature(uint32_t *t) { *t = 36000; return sensor; }
static bool v3d, v3d_broken, black, hdmi_stopped;
static uint32_t clock_starts, clock_now;
bool v3d_power(bool on) { if (v3d_broken) return false; v3d = on; return true; }
bool v3d_powered(void) { return v3d; }
void hdmi_blank(bool b) { CHECK_LATER(!hdmi_stopped); black = b; }
void hdmi_off(enum hdmi_depth d) { CHECK_LATER(d == HDMI_PICTURE); hdmi_stopped = true; }
void hdmi_phy_drive(void) {}
bool pixel_clock_on(uint32_t hz) { clock_starts++; clock_now = hz; return true; }
bool peripherals_powered(void) { return true; }
bool peripheral_pll_on(void) { return true; }
unsigned edid_read(uint8_t *e) { for (int i = 0; i < 128; i++) e[i] = (uint8_t)i; return 1; }
const struct video_mode *edid_choose(const uint8_t *e, unsigned n) { (void)e; (void)n; return &hd; }
const struct video_mode *video_mode_find(uint32_t h) { (void)h; return &hd; }
uint32_t video_mode_hz(const struct video_mode *m) { (void)m; return 60; }
bool hdmi_on(uint32_t p, const struct video_mode *m, const struct surface *s) { (void)p; (void)m; shown = *s; return true; }
void scaler_init(void) {}
void scaler_change(const struct surface *s, uint32_t w, uint32_t h) { (void)w; (void)h; CHECK_LATER(!hdmi_stopped); shown = *s; }
uint32_t scaler_frame_count(void) { static uint32_t n, calls; return calls++ & 1 ? (n += 30) & 63 : n; }

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("mailbox: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint32_t m[1100];
/* Send one tag, with a buffer of `words`. True if it was answered; the answer is at m[5]. */
static bool ask(uint32_t tag, uint32_t words, uint32_t a, uint32_t b)
{
    memset(m, 0xEE, sizeof m);
    m[0] = (6 + words) * 4;
    m[1] = 0;
    m[2] = tag;
    m[3] = words * 4;
    m[4] = 0;
    for (uint32_t i = 0; i < words; i++)
        m[5 + i] = i == 0 ? a : i == 1 ? b : 0;
    m[5 + words] = 0;
    property_message(m, 1024);
    CHECK(m[1] == MESSAGE_OK || m[1] == MESSAGE_BAD);
    CHECK(m[5 + words] == 0 && m[6 + words] == 0xEEEEEEEE);
    return m[1] == MESSAGE_OK && m[4] & TAG_ANSWERED;
}

/* What bcm2708_fb sends to set a mode. */
static void legacy_framebuffer(uint32_t base, uint32_t depth)
{
    const uint32_t bytes = 1920 * depth / 8;
    uint32_t list[] = {
        0, 0, 0x48003, 8, 0, 1920, 1080, 0x48004, 8, 0, 1920, 1080, 0x48005, 4, 0, depth,
        0x48009, 8, 0, 0, 0, 0x40001, 8, 0, base, 0, base ? 0x48008 : 0x40008, 4, 0, base ? bytes : 0, 0,
    };
    list[0] = sizeof list;
    property_message(list, 1024);
    CHECK(list[1] == MESSAGE_OK);
    CHECK(list[5] == 1920 && list[6] == 1080 && list[10] == 1920 && list[11] == 1080 && list[15] == depth);
    CHECK(list[24] == (ARM_RAM | boot.gpu_start) && list[25] == bytes * 1080 && list[29] == bytes);
    CHECK(shown.address == (ARM_RAM | boot.gpu_start) && shown.width == 1920 && shown.pitch == bytes && shown.depth == depth);
}

/* What NetBSD's genfb sends, with the size that the screen likes best: here, more than we can do. */
static void netbsd_framebuffer(uint32_t width, uint32_t height)
{
    uint32_t list[] = {
        0, 0, 0x48003, 8, 0, width, height, 0x48004, 8, 0, width, height, 0x48005, 4, 0, 32, 0x48007, 4, 0, 2,
        0x40001, 8, 0, 4096, 0, 0x40002, 4, 0, 0, 0x40008, 4, 0, 0, 0, 0, 0,
    };
    list[0] = sizeof list;
    property_message(list, 1024);
    CHECK(list[1] == MESSAGE_OK);
    CHECK(list[5] == 1920 && list[6] == 1080 && list[10] == 1920 && list[11] == 1080 && list[15] == 32);
    CHECK(list[23] == (ARM_RAM | boot.gpu_start) && list[24] == 7680 * 1080 && list[32] == 7680);
    CHECK(shown.width == 1920 && shown.height == 1080 && shown.pitch == 7680 && shown.depth == 32);
}

static void linux_asks(void)
{
    CHECK(ask(0x1, 1, 0, 0) && ask(0x2, 1, 0, 0) && ask(0x3, 5, 0, 0) && ask(0x30046, 1, 0xFFFF, 0));
    /* clk-raspberrypi: every clock in the list has a rate between its least and most. */
    CHECK(ask(0x10007, 34, 0, 0) && m[4] == (TAG_ANSWERED | CLOCKS * 8));
    uint32_t list[34];
    memcpy(list, m + 5, sizeof list);
    CHECK(!list[CLOCKS * 2 + 1]);           /* the end */
    for (uint32_t i = 0; i < CLOCKS; i++) {
        uint32_t id = list[i * 2 + 1];
        CHECK(id == i + 1);
        CHECK(ask(0x30007, 3, id, 0) && m[5] == id);
        uint32_t least = m[6];
        CHECK(ask(0x30004, 3, id, 0));
        uint32_t most = m[6];
        CHECK(ask(0x30002, 3, id, 0));
        CHECK(least <= m[6] && m[6] <= most);
        CHECK(ask(0x38001, 3, id, 1) && ask(0x38002, 3, id, 1000));
    }
    CHECK(ask(0x30004, 3, 13, 0) && m[6] >= 120000000);     /* a limit that Linux has for HDMI's */
    /* raspberrypi-cpufreq, and what comes with it. */
    CHECK(ask(0x30007, 3, 3, 0) && m[6] == 700000000 && ask(0x30004, 3, 3, 0) && m[6] == 1000000000);
    CHECK(ask(0x38002, 3, 3, 700000000) && m[6] == 700000000 && speed == 700000000);
    CHECK(ask(0x30003, 2, 1, 0) && m[6] == 1200000 && ask(0x30009, 2, 0, 0) && m[6] == 0);
    CHECK(ask(0x30047, 2, 3, 0) && m[6] == 700001234);
    CHECK(ask(0x38002, 3, 3, 1000000000) && m[6] == 1000000000 && ask(0x30002, 3, 3, 0) && m[6] == 1000000000);
    CHECK(ask(0x30003, 2, 1, 0) && m[6] == 1350000 && ask(0x30003, 2, 2, 0) && m[6] == 1200000);
    CHECK(ask(0x30047, 2, 3, 0) && m[6] == 1000001762);
    CHECK(ask(0x38009, 2, 0, 0) && m[6] == 0 && speed == 700000000 && ask(0x38009, 2, 0, 1) && m[6] == 1);
    CHECK(ask(0x38003, 2, 1, 1400000) && m[6] == 1350000);  /* that isn't up to the OS */
    /* raspberrypi-power */
    CHECK(ask(0x30030, 2, 23, ~0u) && m[6] != ~0u);
    CHECK(ask(0x38030, 2, 10, 1) && m[6] == 1 && ask(0x30030, 2, 10, 0) && m[6] == 1);
    CHECK(ask(0x38030, 2, 10, 0) && m[6] == 0 && ask(0x30030, 2, 10, 5) && m[6] == 0);
    CHECK(ask(0x28001, 2, 3, 1) && m[6] == 1);
    /* bcm2835-sdhost: "you do it". */
    CHECK(ask(0x38042, 3, 0, ~0u) && m[6] == ~0u);
    /* bcm2708_fb: first with memory of its own, which we don't take. */
    CHECK(ask(0x40013, 1, 0, 0) && m[5] == 1 && ask(0x40014, 10, 0, 0) && m[6] == 1920 && m[8] == 32);
    CHECK(ask(0x48013, 1, 0, 0));
    legacy_framebuffer(0x9A000000, 32);
    legacy_framebuffer(0, 16);
    legacy_framebuffer(0, 32);
    netbsd_framebuffer(3840, 2160);
    netbsd_framebuffer(1920, 1080);
    /* More in memory than shows is still there if it's asked for: two pages. */
    CHECK(ask(0x48003, 2, 1280, 720) && ask(0x48004, 2, 1280, 1440) && m[5] == 1280 && m[6] == 1440);
    legacy_framebuffer(0, 32);
    CHECK(ask(0x40002, 1, 1, 0) && m[5] == 1 && black && ask(0x40002, 1, 0, 0) && !black);
    /* The rest. */
    CHECK(ask(0x30048, 0, 0, 0));
    CHECK(ask(0x10003, 2, 0, 0) && !memcmp(m + 5, "\xB8\x27\xEB\x34\x56\x78", 6));
    CHECK(ask(0x10004, 2, 0, 0) && m[5] == 0x12345678 && !m[6]);
    CHECK(ask(0x30020, 34, 0, 0) && !m[6] && !memcmp(m + 7, edid, 128));
    CHECK(ask(0x30020, 34, 1, 0) && m[6] == 1);
    CHECK(ask(0x30021, 10, 2, 6) && m[7] == 102 && m[12] == 107);
    CHECK(!ask(0x30021, 10, 3, 6) && !ask(0x30021, 10, ~0u, 2) && !ask(0x30021, 4, 0, 8));
    CHECK(ask(0x50001, 256, 0, 0) && !strcmp((char *)(m + 5), "root=/dev/x"));
    CHECK(!ask(0x50001, 2, 0, 0));
    /* Never: they'd write to memory that can't be erased. */
    CHECK(!ask(0x38021, 10, 0, 1));
}

/* vc4-kms-v3d */
static void linux_takes_the_display(void)
{
    /* 3D: on, off to reset it, and refused if it doesn't work, or Linux would hang using it. */
    CHECK(ask(0x38030, 2, 11, 1) && m[6] == 1 && v3d && ask(0x30030, 2, 11, 0) && m[6] == 1);
    CHECK(ask(0x38030, 2, 11, 0) && m[6] == 0 && !v3d);
    v3d_broken = true;
    CHECK(!ask(0x38030, 2, 11, 1) && m[1] == MESSAGE_BAD && ask(0x30030, 2, 11, 9) && m[6] == 0);
    v3d_broken = false;
    /* The pixel clock isn't Linux's until the display is. */
    CHECK(ask(0x30004, 3, 9, 0) && m[6] == 162000000 && ask(0x30007, 3, 9, 7) && m[6] == 0);
    CHECK(ask(0x38002, 3, 9, 65000000) && m[6] == 148500000 && !clock_starts);
    CHECK(ask(0x30066, 0, 0, 0) && hdmi_stopped && ask(0x30066, 0, 0, 0));
    CHECK(ask(0x30002, 3, 9, 0) && m[6] == 148500000);
    CHECK(ask(0x38002, 3, 9, 148500000) && m[6] == 148500000 && !clock_starts);
    CHECK(ask(0x38002, 3, 9, 25175000) && m[6] == 25175000 && clock_now == 25175000);
    CHECK(ask(0x38002, 3, 9, 0) && m[6] == 25175000 && ask(0x38002, 3, 9, 162000001) && m[6] == 25175000);
    CHECK(clock_starts == 1);
    /* HDMI's own clock is 1% faster than any of them, as Linux wants. */
    CHECK(ask(0x38002, 3, 13, 163620000) && m[6] >= 163620000);
    /* And the picture isn't ours any more: these must not change it. */
    CHECK(ask(0x40001, 2, 16, 0) && m[5] == 0 && m[6] == 0);
    CHECK(ask(0x48009, 2, 0, 10) && ask(0x40002, 1, 1, 0) && !black);
}

static void bad_messages(void)
{
    CHECK(!ask(0x3FFFF, 2, 0, 0) && m[1] == MESSAGE_BAD && !(m[4] & TAG_ANSWERED));
    CHECK(!ask(0x10005, 1, 0, 0) && !ask(0x1, 0, 0, 0));    /* too small */
    sensor = false;                         /* one that doesn't work isn't the whole message's fault */
    CHECK(!ask(0x30006, 2, 0, 0) && m[1] == MESSAGE_OK);
    sensor = true;
    /* It stops at the one that it doesn't know. */
    uint32_t list[] = { 0, 0, 0x2, 4, 0, 0, 0x3FFFF, 4, 0, 0, 0x2, 4, 0, 0, 0 };
    list[0] = sizeof list;
    property_message(list, 1024);
    CHECK(list[1] == MESSAGE_BAD && list[4] == (TAG_ANSWERED | 4) && !list[8] && !list[12]);
    uint32_t cut[] = { 24, 0, 0x2, 0xFFFFFFFF, 0, 0, 7 };
    property_message(cut, 1024);
    CHECK(cut[1] == MESSAGE_BAD && cut[6] == 7);
    /* Anything at all: it stays inside the message (which the sanitizer sees). */
    for (int i = 0; i < 300000; i++) {
        uint32_t words = (uint32_t)rand() % 40, *r = malloc((6 + words) * 4);
        static const uint32_t groups[] = { 0, 0x10000, 0x20000, 0x30000, 0x40000, 0x48000, 0x38000, 0x50000 };
        for (uint32_t j = 0; j < 6 + words; j++)
            r[j] = rand() & 1 ? (uint32_t)rand() : (uint32_t)rand() % 9;
        r[0] = (6 + words) * 4;
        r[1] = 0;
        r[2] = groups[rand() % 8] | (uint32_t)rand() % 0x50;
        r[3] = words * 4;
        if (r[2] != 0x40001 && r[2] != 0x4800E)     /* only because they're slow */
            property_message(r, 1024);
        free(r);
    }
}

static void broadcoms(void)
{
    /* Where ours is right to be different: the versions, how the memory is divided, what we don't turn
     * on, the other clocks, and the sensor. */
    static const uint32_t different[] = {
        0x1, 0x3, 0x10005, 0x10006, 0x20002, 0x30001, 0x30002, 0x30004, 0x30006,
        0x30007, 0x30030, 0x30047,
    };
    char line[1000];
    unsigned same = 0, answered = 0;
    while (fgets(line, sizeof line, stdin) && line[0] != '\n') {
        uint32_t want[64], n = 0, tag = (uint32_t)strtoul(line, 0, 16);
        char *p = strrchr(line, ':');
        if (!p || strstr(p, "refused"))
            continue;
        for (p++; n < 64; n++) {
            char *end;
            want[n] = (uint32_t)strtoul(p, &end, 16);
            if (end == p)
                break;
            p = end;
        }
        CHECK(n && ask(tag, n, tag == 0x10007 ? 0 : want[0], 0));
        answered++;
        bool compare = true;
        for (unsigned i = 0; i < sizeof different / 4; i++)
            compare = compare && tag != different[i];
        if (!compare)
            continue;
        if (memcmp(m + 5, want, n * 4)) {
            printf("mailbox: not what Broadcom's says (we say %08x %08x): %s", m[5], m[6], line);
            exit(1);
        }
        same++;
    }
    if (answered)
        printf("mailbox: all %u of Broadcom's answers have one, and %u should be the same and are\n", answered, same);
    else
        printf("mailbox: no capture, so not compared with Broadcom's\n");
}

static int part(const struct surface *s, uint32_t x, uint32_t y, int c)
{
    uint32_t word = framebuffer[y * s->pitch / 4 + x * s->depth / 32];
    if (s->depth == 32)
        return word >> (16 - 8 * c) & 0xFF;
    word >>= x % 2 * 16;
    return c == 0 ? word >> 8 & 0xF8 : c == 1 ? word >> 3 & 0xFC : word << 3 & 0xF8;
}

/* It's smooth everywhere, with no seams where its patches meet, nor anything that wrapped round. */
static void check_splash(const struct surface *s)
{
    const int most = s->depth == 32 ? 3 : 16;
    bool smooth = true;
    for (uint32_t y = 0; y < s->height; y++)
        for (uint32_t x = 0; x < s->width; x++)
            for (int c = 0; c < 3; c++)
                smooth &= (!x || abs(part(s, x, y, c) - part(s, x - 1, y, c)) <= most) &&
                          (!y || abs(part(s, x, y, c) - part(s, x, y - 1, c)) <= most);
    CHECK(smooth);
    const uint32_t right = s->width - 1, bottom = s->height - 1;
    CHECK(part(s, 0, 0, 0) > 0xC0 && part(s, 0, 0, 2) < 0x80);              /* red */
    CHECK(part(s, right, 0, 2) > 0xC0 && part(s, right, 0, 0) < 0x40);      /* blue */
    CHECK(part(s, 0, bottom, 2) > 0xA0 && part(s, 0, bottom, 1) < 0x40);    /* purple */
}

int main(void)
{
    boot.arm_size = 496u << 20;
    boot.gpu_start = 496u << 20;
    strcpy(boot.command_line, "root=/dev/x");
    CHECK(screen_on(true) == 0);
    struct surface s;
    CHECK(screen_for_linux(true, 16, &s) && s.width == 1920 && s.height == 1080 && s.pitch == 3840);
    check_splash(&s);
    CHECK(screen_for_linux(true, 32, &s) && s.width == 1920 && s.height == 1080 && s.pitch == 7680);
    check_splash(&s);
    CHECK(s.address == (ARM_RAM | 496u << 20));
    broadcoms();
    boot.gpu_start = 508u << 20;            /* no config.txt: there isn't room for all of it */
    CHECK(screen_for_linux(false, 32, &s) && s.width == 1280 && s.height == 720 && s.depth == 16 && !framebuffer[0]);
    boot.gpu_start = 496u << 20;
    CHECK(screen_for_linux(false, 32, &s) && s.width == 1920);
    /* Changing pages is quick: the serial port has no part in it. */
    uint32_t flip[] = { 0, 0, 0x48009, 8, 8, 0, 0, 0x4800E, 4, 4, 0, 0 };
    flip[0] = sizeof flip;
    logged = 0;
    property_message(flip, 1024);
    CHECK(flip[1] == MESSAGE_OK && flip[4] == (TAG_ANSWERED | 8) && flip[9] == (TAG_ANSWERED | 4) && !logged);
    CHECK(ask(0x10005, 2, 0, 0) && logged);
    linux_asks();
    linux_takes_the_display();
    bad_messages();
    printf("mailbox: %u things right\n", checks);
    return 0;
}
