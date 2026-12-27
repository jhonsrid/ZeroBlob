// SPDX-License-Identifier: GPL-2.0-only
/* src/vpu/display.c, src/modes.c and edid.c: which mode does each config.txt choose, and what is Linux told? */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hw.h"
#include "boot.h"
#include "config.h"
#include "display.h"
#include "edid.h"
#include "hdmi.h"
#include "screen.h"

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("display: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static struct screen_wants got;
void screen_want(const struct screen_wants *w) { got = *w; edid_most_khz = w->most_khz; }
struct hdmi_format hdmi_format;
uint32_t core_hz = 250000000;
uint32_t reg_read(uint32_t r) { (void)r; return 0; }
void reg_write(uint32_t r, uint32_t v) { (void)r; (void)v; }
uint32_t now_us(void) { static uint32_t t; return t += 100; }
void wait_us(uint32_t us) { (void)us; }
static char log_text[2000];
void fw_log(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    size_t n = strlen(log_text);
    vsnprintf(log_text + n, sizeof log_text - n, fmt, a);
    va_end(a);
}
static uint8_t file[300];
static uint32_t file_length;
const char *boot_text_file(const char *name, uint32_t *length)
{
    CHECK(!strcmp(name, "edid.dat"));
    *length = file_length;
    return file_length ? (const char *)file : 0;
}

static const char *with(const char *config)
{
    static const struct config_board board = { .type = 9 };
    log_text[0] = 0;
    config_parse(config, (uint32_t)strlen(config), &board);
    display_configure();
    return display_for_linux();
}
static bool is(uint32_t khz, unsigned w, unsigned hf, unsigned hs, unsigned hb, unsigned h, unsigned vf, unsigned vs, unsigned vb)
{
    const struct video_mode *m = got.mode;
    return m && m->pixel_khz == khz && m->width == w && m->h_front == hf && m->h_sync == hs && m->h_back == hb &&
           m->height == h && m->v_front == vf && m->v_sync == vs && m->v_back == vb;
}
static void sum(uint8_t *block)
{
    uint8_t s = 0;
    for (int i = 0; i < 127; i++)
        s = (uint8_t)(s + block[i]);
    block[127] = (uint8_t)-s;
}

int main(void)
{
    /* Without any of the options, nothing changes. */
    CHECK(!*with("") && !got.mode && !got.edid && !got.no_edid && !got.off && !got.width && !got.height);
    CHECK(got.most_khz == 163683 && !hdmi_format.dvi && !hdmi_format.colours && !*log_text);

    /* By number. */
    CHECK(!strcmp(with("hdmi_group=1\nhdmi_mode=16"), "video=HDMI-A-1:1920x1080M@60 "));
    CHECK(is(148500, 1920, 88, 44, 148, 1080, 4, 5, 36) && got.mode->vic == 16);
    CHECK(!strcmp(with("hdmi_group=1\nhdmi_mode=19\n"), "video=HDMI-A-1:1280x720M@50 ") && got.mode->vic == 19);
    CHECK(!strcmp(with("hdmi_group=2\nhdmi_mode=82"), "video=HDMI-A-1:1920x1080M@60 ") && !got.mode->vic);
    CHECK(!strcmp(with("hdmi_group=2\nhdmi_mode=16"), "video=HDMI-A-1:1024x768M@60 "));
    CHECK(!*with("hdmi_group=2\nhdmi_mode=16\ndisable_fw_kms_setup=1") && got.mode);
    CHECK(!*with("hdmi_group=1\nhdmi_mode=5") && !got.mode && strstr(log_text, "isn't possible"));
    CHECK(!*with("hdmi_group=1\nhdmi_mode=97") && !got.mode);
    CHECK(!*with("hdmi_group=2\nhdmi_mode=87") && !got.mode);
    CHECK(!*with("hdmi_mode=4") && !got.mode && strstr(log_text, "needs hdmi_group"));
    unsigned found = 0;
    for (uint32_t g = 0; g < 4; g++)
        for (uint32_t n = 0; n < 300; n++) {
            const struct video_mode *m = video_mode_number(g, n);
            if (!m)
                continue;
            found++;
            char name[20];
            snprintf(name, sizeof name, "%ux%u", m->width, m->height);
            uint32_t hz = video_mode_hz(m);
            CHECK(video_mode_possible(m) && !strcmp(name, m->name) && hz >= 24 && hz <= 85);
        }
    CHECK(found == 64);
    /* The ones that we had already are the same (but for 640x480's clock: 60 Hz, and 59.94). */
    static const unsigned same[6][2] = { { 1, 16 }, { 1, 4 }, { 1, 1 }, { 2, 35 }, { 2, 16 }, { 2, 9 } };
    for (unsigned i = 0; i < 6; i++) {
        struct video_mode a = *video_mode_number(same[i][0], same[i][1]), b = video_modes[i];
        CHECK(a.width == b.width && a.h_front == b.h_front && a.h_sync == b.h_sync && a.h_back == b.h_back);
        CHECK(a.height == b.height && a.v_front == b.v_front && a.v_sync == b.v_sync && a.v_back == b.v_back);
        CHECK(a.vic == b.vic && a.h_positive == b.h_positive && a.v_positive == b.v_positive);
        CHECK(a.pixel_khz == b.pixel_khz || a.pixel_khz == 25175);
    }

    /* Worked out. VESA's own modes that were made this way come out exactly. */
    CHECK(!strcmp(with("hdmi_cvt=1920 1080 60 3 0 0 1\nhdmi_group=2\nhdmi_mode=87"), "video=HDMI-A-1:1920x1080M@60 "));
    CHECK(is(138500, 1920, 48, 32, 80, 1080, 3, 5, 23));
    CHECK(got.mode->h_positive && !got.mode->v_positive);
    with("hdmi_cvt=1280 800 60 5\nhdmi_group=2\nhdmi_mode=87");
    CHECK(is(83500, 1280, 72, 128, 200, 800, 3, 6, 22));
    with("hdmi_cvt=1680 1050 60 5\nhdmi_group=2\nhdmi_mode=87");
    CHECK(is(146250, 1680, 104, 176, 280, 1050, 3, 6, 30));
    with("hdmi_cvt=1024 600 60 3\nhdmi_group=2\nhdmi_mode=87");
    CHECK(is(49000, 1024, 48, 96, 144, 600, 3, 10, 11) && video_mode_hz(got.mode) == 60);
    static const char *const bad[] = { "480 320 60", "1920 1200 85", "1920 1080", "1024 600 60 3 1", "1024 600 60 3 0 1", "4000 9 60", "x" };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        char text[100];
        snprintf(text, sizeof text, "hdmi_cvt=%s\nhdmi_group=2\nhdmi_mode=87", bad[i]);
        CHECK(!*with(text) && !got.mode);
    }
    for (int w = 640; w <= 1920; w += 40)
        for (int h = 350; h <= 1200; h += 10)
            for (int hz = 24; hz <= 85; hz++)
                for (int reduced = 0; reduced < 2; reduced++) {
                    char text[100];
                    snprintf(text, sizeof text, "hdmi_cvt=%d %d %d 3 0 0 %d\nhdmi_group=2\nhdmi_mode=87", w, h, hz, reduced);
                    with(text);
                    if (got.mode) {
                        int off = (int)video_mode_hz(got.mode) - hz;
                        /* Reduced blanking has at least so many lines, which slows small modes. */
                        CHECK(off >= (reduced ? -3 : -1) && off <= 1 && video_mode_possible(got.mode));
                    }
                }

    /* All of it. */
    with("hdmi_timings=800 0 40 48 88 480 1 13 3 32 0 0 0 60 0 32000000 6\nhdmi_group=2\nhdmi_mode=87");
    CHECK(is(32000, 800, 40, 48, 88, 480, 13, 3, 32) && !got.mode->h_positive && got.mode->v_positive);
    CHECK(!*with("hdmi_timings=800 0 40 48 88 480 0 13 3 32 0 0 0 60 1 32000000 6\nhdmi_group=2\nhdmi_mode=87"));
    CHECK(!*with("hdmi_timings=800 0 40 48\nhdmi_group=2\nhdmi_mode=87"));

    /* The rest. */
    CHECK(!strcmp(with("hdmi_safe=1\nhdmi_group=1\nhdmi_mode=16"), "video=HDMI-A-1:640x480M@60D ") && got.no_edid);
    CHECK(!strcmp(with("hdmi_force_hotplug=1\nhdmi_ignore_hotplug=1"), "video=HDMI-A-1:D ") && !got.off);
    CHECK(!strcmp(with("hdmi_ignore_hotplug=1"), "video=HDMI-A-1:d ") && got.off);
    with("hdmi_ignore_edid=1");
    CHECK(!got.no_edid);
    with("hdmi_ignore_edid=0xa5000080");
    CHECK(got.no_edid);
    with("hdmi_drive=1\nhdmi_pixel_encoding=2\nframebuffer_width=800\nframebuffer_height=600");
    CHECK(hdmi_format.dvi && hdmi_format.colours == HDMI_COLOURS_FULL && got.width == 800 && got.height == 600);
    with("hdmi_drive=2\nhdmi_pixel_encoding=1");
    CHECK(!hdmi_format.dvi && hdmi_format.colours == HDMI_COLOURS_LIMITED);
    with("hdmi_pixel_encoding=3");
    CHECK(!hdmi_format.colours && strstr(log_text, "isn't possible"));

    /* A screen that prefers 1080p, and has 1024x768 too; from a file. */
    static const uint8_t start[8] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    static const uint8_t hd[18] = { 0x02, 0x3A, 0x80, 0x18, 0x71, 0x38, 0x2D, 0x40, 0x58, 0x2C, 0x45, 0, 0, 0, 0, 0, 0, 0x1E };
    memcpy(file, start, 8);
    memcpy(file + 54, hd, 18);
    file[36] = 8;
    sum(file);
    file_length = 128;
    with("hdmi_edid_file=1");
    CHECK(got.edid && got.edid_blocks == 1 && edid_choose(got.edid, 1)->vic == 16);
    with("hdmi_edid_file=1\nhdmi_max_pixel_freq=100000000");
    CHECK(edid_choose(got.edid, 1)->width == 1024);
    file[126] = 1;
    sum(file);
    file[128] = 2;
    sum(file + 128);
    file_length = 300;
    with("hdmi_edid_file=1");
    CHECK(got.edid_blocks == 2);
    file[200]++;
    with("hdmi_edid_file=1");
    CHECK(got.edid_blocks == 1);
    file[20]++;
    with("hdmi_edid_file=1");
    CHECK(!got.edid && !got.edid_blocks && *log_text);
    file_length = 0;
    with("hdmi_edid_file=1");
    CHECK(!got.edid && *log_text);
    printf("display: %u things right\n", checks);
    return 0;
}
