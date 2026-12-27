// SPDX-License-Identifier: GPL-2.0-only
/*
 * https://www.raspberrypi.com/documentation/computers/legacy_config_txt.html. A mode that's asked for is
 * used whatever the screen says that it can show.
 */
#include "display.h"
#include "boot.h"
#include "clocks.h"
#include "config.h"
#include "edid.h"
#include "hdmi.h"
#include "hw.h"
#include "screen.h"

#define IGNORE_EDID     ((int32_t)0xA5000080)       /* so that it's never by accident */
#define GROUP_TV        1
#define GROUP_MONITOR   2
#define CUSTOM          87

static struct video_mode custom;
static struct screen_wants wants;
static bool connected;                      /* hdmi_force_hotplug */

/* Up to this many numbers, with spaces between them. Returns how many there are. */
static unsigned numbers(const char *text, int32_t *to, unsigned most)
{
    unsigned n = 0;
    while (text && n < most) {
        while (*text == ' ' || *text == '\t')
            text++;
        if (!config_parse_number(&text, &to[n]))
            break;
        n++;
    }
    return n;
}

/* All of a mode, as it is. */
static bool from_timings(struct video_mode *m)
{
    int32_t v[17];
    if (numbers(config_text("hdmi_timings"), v, 17) < 16)
        return false;
    for (unsigned i = 0; i < 10; i++)
        if (v[i] < 0 || v[i] > 0xFFFF)
            return false;
    if (v[12] > 1 || v[14] || v[15] <= 0)   /* repeated pixels, or interlaced */
        return false;
    *m = (struct video_mode){
        .name = "hdmi_timings", .pixel_khz = (uint32_t)v[15] / 1000,
        .width = (uint16_t)v[0], .h_front = (uint16_t)v[2], .h_sync = (uint16_t)v[3], .h_back = (uint16_t)v[4],
        .height = (uint16_t)v[5], .v_front = (uint16_t)v[7], .v_sync = (uint16_t)v[8], .v_back = (uint16_t)v[9],
        .h_positive = v[1], .v_positive = v[6],
    };
    return true;
}

/* A size and a rate: the rest is worked out by VESA's "coordinated video timings", as in Linux's
 * drm_cvt_mode (drivers/gpu/drm/drm_modes.c). */
static bool from_cvt(struct video_mode *m)
{
    int32_t v[7] = { 0, 0, 0, 3 };
    if (numbers(config_text("hdmi_cvt"), v, 7) < 3 || v[0] < 640 || v[0] > 1920 || v[1] < 350 || v[1] > 1200 ||
        v[2] < 24 || v[2] > 85 || v[4] || v[5])     /* margins, or interlaced */
        return false;
    const uint32_t w = (uint32_t)v[0] & ~7u, h = (uint32_t)v[1], hz = (uint32_t)v[2];
    /* The length of this says what shape it is. */
    static const uint8_t shapes[][3] = { { 4, 3, 4 }, { 16, 9, 5 }, { 16, 10, 6 }, { 5, 4, 7 }, { 15, 9, 7 } };
    uint32_t sync = 10;
    for (unsigned i = 0; i < sizeof shapes / sizeof shapes[0]; i++)
        if (sync == 10 && h % shapes[i][1] == 0 && h * shapes[i][0] / shapes[i][1] == (uint32_t)v[0])
            sync = shapes[i][2];

    uint32_t ns, blank_w, sync_w, front_w, blank_h;         /* ns: for a line */
    if (v[6]) {
        ns = (1000000000 - 460000 * hz) / (h * hz);
        blank_h = 460000 / ns + 1;
        if (blank_h < 3 + sync + 6)
            blank_h = 3 + sync + 6;
        blank_w = 160;
        sync_w = 32;
        front_w = 48;
    } else {
        ns = (1000000000 - 550000 * hz) / ((h + 3) * hz);
        blank_h = 550000 / ns + 1;
        if (blank_h < sync + 3)
            blank_h = sync + 3;
        blank_h += 3;
        uint32_t share = 30000 - 300 * ns / 1000;           /* of the line, in thousandths of 1% */
        if (ns > 100000 || share < 20000)
            share = 20000;
        blank_w = w * share / (100000 - share) & ~15u;
        uint32_t start = w + blank_w / 2 - (w + blank_w) * 8 / 100;
        start += 8 - start % 8;
        front_w = start - w;
        sync_w = blank_w / 2 - front_w;
    }
    *m = (struct video_mode){
        .name = "hdmi_cvt", .pixel_khz = (w + blank_w) * 1000000 / ns / 250 * 250,
        .width = (uint16_t)w, .h_front = (uint16_t)front_w, .h_sync = (uint16_t)sync_w,
        .h_back = (uint16_t)(blank_w - front_w - sync_w),
        .height = (uint16_t)h, .v_front = 3, .v_sync = (uint16_t)sync, .v_back = (uint16_t)(blank_h - 3 - sync),
        .h_positive = v[6], .v_positive = !v[6],
    };
    return true;
}

static const struct video_mode *asked_for(int32_t group, int32_t number)
{
    if (group != GROUP_TV && group != GROUP_MONITOR) {
        if (group || number)
            fw_log("display: hdmi_mode needs hdmi_group=1 or 2\n");
        return 0;
    }
    if (group == GROUP_MONITOR && number == CUSTOM) {
        if ((from_timings(&custom) || from_cvt(&custom)) && video_mode_possible(&custom))
            return &custom;
    } else {
        const struct video_mode *m = video_mode_number((uint32_t)group, (uint32_t)number);
        if (m)
            return m;
    }
    fw_log("display: hdmi_group=%d hdmi_mode=%d isn't possible\n", (int)group, (int)number);
    return 0;
}

void display_configure(void)
{
    static uint8_t file[2 * EDID_BLOCK];
    bool safe = config_number("hdmi_safe", 0);
    wants = (struct screen_wants){ .most_khz = HSM_KHZ };
    connected = safe || config_number("hdmi_force_hotplug", 0);
    wants.off = !connected && config_number("hdmi_ignore_hotplug", 0);
    wants.no_edid = safe || config_number("hdmi_ignore_edid", 0) == IGNORE_EDID;
    wants.mode = safe ? asked_for(GROUP_MONITOR, 4)
                      : asked_for(config_number("hdmi_group", 0), config_number("hdmi_mode", 0));
    int32_t most = config_number("hdmi_max_pixel_freq", 0);
    if (most > 0)
        wants.most_khz = (uint32_t)most / 1000;
    if (!wants.no_edid && config_number("hdmi_edid_file", 0)) {
        uint32_t length = 0;
        const char *text = boot_text_file("edid.dat", &length);
        for (uint32_t i = 0; text && i < length && i < sizeof file; i++)
            file[i] = (uint8_t)text[i];
        wants.edid = file;
        wants.edid_blocks = text ? edid_check(file, length) : 0;
        if (!wants.edid_blocks) {
            fw_log("display: no edid.dat, or it isn't one\n");
            wants.edid = 0;
        }
    }
    int32_t width = config_number("framebuffer_width", 0), height = config_number("framebuffer_height", 0);
    wants.width = width > 0 ? (uint32_t)width : 0;
    wants.height = height > 0 ? (uint32_t)height : 0;
    screen_want(&wants);

    hdmi_format.dvi = config_number("hdmi_drive", 2) == 1;
    int32_t encoding = config_number("hdmi_pixel_encoding", 0);
    hdmi_format.colours = encoding == 1 ? HDMI_COLOURS_LIMITED : encoding == 2 ? HDMI_COLOURS_FULL
                                                                               : HDMI_COLOURS_USUAL;
    if (encoding < 0 || encoding > 2)
        fw_log("display: hdmi_pixel_encoding=%d isn't possible\n", (int)encoding);
}

static char *add(char *to, const char *text)
{
    while (*text)
        *to++ = *text++;
    return to;
}
static char *add_number(char *to, uint32_t v)
{
    char digits[10];
    unsigned n = 0;
    do
        digits[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n)
        *to++ = digits[--n];
    return to;
}

const char *display_for_linux(void)
{
    static char text[64];
    char *to = text;
    const struct video_mode *m = wants.mode;
    if (!config_number("disable_fw_kms_setup", 0) && (m || connected || wants.off)) {
        to = add(to, "video=HDMI-A-1:");
        if (wants.off) {
            to = add(to, "d");
        } else {
            if (m) {
                to = add_number(to, m->width);
                to = add(to, "x");
                to = add_number(to, m->height);
                to = add(to, "M@");
                to = add_number(to, video_mode_hz(m));
            }
            if (connected)
                to = add(to, "D");
        }
        to = add(to, " ");
    }
    *to = 0;
    return text;
}
