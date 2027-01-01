// SPDX-License-Identifier: GPL-2.0-only
#include "screen.h"
#include "uart.h"
#include "arm.h"
#include "boot.h"
#include "clocks.h"
#include "core.h"
#include "edid.h"
#include "hdmi.h"
#include "hw.h"
#include "runtime.h"
#include "scaler.h"
#include "sdram.h"

/* The framebuffer has all of the GPU's memory but our own. */
#define FB_ADDRESS      boot.gpu_start
#define FB_SPACE        (LOG_ADDRESS - boot.gpu_start)

/* What Broadcom's firmware calls them: from the top bit of RGB565, and the first byte of the other. */
#define ORDER_RGB       1u
#define ORDER_BGR       0u

/* What the OS has asked for, and what it was last given. */
struct layout {
    uint32_t width, height;             /* stretched to fill the screen */
    uint32_t whole_width, whole_height; /* in memory, of which that much shows */
    uint32_t x, y;                      /* from here */
    uint32_t depth;                     /* 16 or 32 bits to a pixel */
};
static struct layout wanted, given;
static uint32_t asked_width, asked_height;  /* to show, before we made it fit the screen */
static bool allocated, blank, released;
static uint32_t pixel_hz;
static const struct video_mode *mode;

static uint32_t pitch(const struct layout *l) { return (l->whole_width * (l->depth / 8) + 31) & ~31u; }

static uint32_t clamp(uint32_t v, uint32_t low, uint32_t high)
{
    return v < low ? low : v > high ? high : v;
}

static struct surface surface(const struct layout *l)
{
    /* The scaler has to use the same view of it as the ARM: the L2 cache raises an exception if
     * it holds something under one address and it's then used through another. */
    return (struct surface){
        .address = (arm_ram | FB_ADDRESS) + l->y * pitch(l) + l->x * (l->depth / 8),
        .width = l->width, .height = l->height, .pitch = pitch(l), .depth = l->depth,
    };
}

#ifndef RAM_POINTER                         /* tests/test_mailbox.c has its own */
#define RAM_POINTER(view, address) ((volatile uint32_t *)((view) | (address)))
#endif
static volatile uint32_t *memory(void) { return RAM_POINTER(arm_ram, FB_ADDRESS); }

/* The splash: a few colours, each row a little further round than the last, blended into each other by a
 * quadratic B-spline. That has no visible joins, and only needs two additions a pixel for each of
 * red, green and blue. Nothing is outside the range of the colours it blends: they stay clear of 0, for
 * the rounding, and of 0xFF, for the dither. */
#define PATCHES_ACROSS  4
#define PATCHES_DOWN    2
#define SPLASH_BITS     20                  /* of fraction */
static const uint32_t splash_colours[PATCHES_DOWN + 2][PATCHES_ACROSS + 2] = {
    { 0xF04030, 0xF08010, 0xE0D010, 0x30E060, 0x10B0F0, 0x3040F0 },
    { 0xF01070, 0xF04020, 0xF0B010, 0x80E030, 0x10D0C0, 0x1070F0 },
    { 0xC010D0, 0xF01080, 0xF06020, 0xE0D010, 0x30E070, 0x10B0F0 },
    { 0x5020F0, 0xB010E0, 0xF02070, 0xF09010, 0xA0E020, 0x10D0B0 },
};

/* A point on the curve, at/size of the way through the patch that p[0] to p[2] shape. */
static int32_t blend(const int32_t p[3], uint32_t at, uint32_t size)
{
    int32_t t = (int32_t)((at << 10) / size), u = 1024 - t;
    return (p[0] * u * u + p[1] * (1024 * 1024 + 2 * t * u) + p[2] * t * t) >> (21 - SPLASH_BITS / 2);
}

static void draw_splash(const struct layout *l)
{
    /* An even spread of thresholds: without it, 16 bits to a pixel shows as bands. */
    static const uint8_t dither[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 },
    };
    const bool deep = l->depth == 32;
    for (uint32_t y = 0; y < l->height; y++) {
        volatile uint32_t *out = memory() + y * pitch(l) / 4;
        const uint32_t down = y * PATCHES_DOWN / l->height;
        const uint32_t top = (down * l->height + PATCHES_DOWN - 1) / PATCHES_DOWN;
        const uint32_t bottom = ((down + 1) * l->height + PATCHES_DOWN - 1) / PATCHES_DOWN;

        int32_t row[3][PATCHES_ACROSS + 2]; /* this row's colours, with 10 bits of fraction */
        for (uint32_t c = 0; c < 3; c++)
            for (uint32_t i = 0; i < PATCHES_ACROSS + 2; i++) {
                int32_t p[3];
                for (uint32_t j = 0; j < 3; j++)
                    p[j] = splash_colours[down + j][i] >> (16 - 8 * c) & 0xFF;
                row[c][i] = blend(p, y - top, bottom - top);
            }

        int32_t add[4], add_green[4];       /* up to one step of what the pixel can hold */
        for (uint32_t i = 0; i < 4; i++) {
            add[i] = dither[y & 3][i] << (SPLASH_BITS - 4 + (deep ? 0 : 3));
            add_green[i] = dither[y & 3][i] << (SPLASH_BITS - 4 + (deep ? 0 : 2));
        }

        uint32_t x = 0, pair = 0;
        for (uint32_t across = 0; across < PATCHES_ACROSS; across++) {
            const uint32_t end = (across + 1) * l->width / PATCHES_ACROSS;
            const int32_t n = (int32_t)(end - x);
            int32_t v[3], step[3], more[3]; /* the colour, what to add to it, and what to add to that */
            for (uint32_t c = 0; c < 3; c++) {
                const int32_t *p = &row[c][across], scale = 1 << (SPLASH_BITS - 10);
                v[c] = (p[0] + p[1]) * (scale / 2);
                more[c] = (p[0] - 2 * p[1] + p[2]) * scale / n / n;
                step[c] = (p[1] - p[0]) * scale / n + more[c] / 2;
            }
            /* By name, so that they're all in registers: this is most of the time it takes. */
            int32_t r = v[0], g = v[1], b = v[2], r_step = step[0], g_step = step[1], b_step = step[2];
            const int32_t r_more = more[0], g_more = more[1], b_more = more[2];
            for (; x < end; x++) {
                const uint32_t red = (uint32_t)(r + add[x & 3]) >> SPLASH_BITS;
                const uint32_t green = (uint32_t)(g + add_green[x & 3]) >> SPLASH_BITS;
                const uint32_t blue = (uint32_t)(b + add[x & 3]) >> SPLASH_BITS;
                r += r_step, r_step += r_more;
                g += g_step, g_step += g_more;
                b += b_step, b_step += b_more;
                if (deep) {
                    *out++ = red << 16 | green << 8 | blue;
                } else {                    /* written two at a time */
                    uint32_t pixel = (red & 0xF8) << 8 | (green & 0xFC) << 3 | blue >> 3;
                    if (x & 1)
                        *out++ = pair | pixel << 16;
                    else
                        pair = pixel;
                }
            }
        }
    }
}

static void clear(const struct layout *l)
{
    volatile uint32_t *p = memory();
    for (uint32_t i = 0, n = pitch(l) / 4 * l->whole_height; i < n; i++)
        p[i] = 0;
}

static uint8_t edid[2 * EDID_BLOCK];
static unsigned edid_blocks;

const uint8_t *screen_edid(uint32_t block) { return block < edid_blocks ? edid + block * EDID_BLOCK : 0; }

static struct screen_wants wants;
void screen_want(const struct screen_wants *w)
{
    wants = *w;
    edid_most_khz = w->most_khz;
}

enum screen_problem screen_on(bool splash)
{
    if (wants.off) {                        /* but the OS's other devices need this */
        fw_log("screen: off\n");
        return peripheral_pll_on() ? 0 : SCREEN_NO_PLL;
    }
    progress = 10;
    edid_blocks = wants.no_edid ? 0 : wants.edid ? wants.edid_blocks : edid_read(edid);
    for (uint32_t i = 0; wants.edid && i < edid_blocks * EDID_BLOCK; i++)
        edid[i] = wants.edid[i];
    mode = wants.mode ? wants.mode : edid_choose(edid, edid_blocks);
    if (!mode)
        mode = video_mode_find(1080);
    fw_log("screen: %s, %ux%u, %u kHz\n", mode->name, mode->width, mode->height,
           (unsigned)mode->pixel_khz);
    wanted = (struct layout){ mode->width, mode->height, mode->width, mode->height, 0, 0, 16 };
    pixel_hz = mode->pixel_khz * 1000;
    progress = 1;
    if (!peripheral_pll_on())
        return SCREEN_NO_PLL;

    const uint32_t w = clamp(1280, 0, mode->width), h = clamp(720, 0, mode->height);
    const struct layout first = { w, h, w, h, 0, 0, 16 };
    progress = 2;
    if (splash)
        draw_splash(&first);
    else
        clear(&first);
    progress = 3;
    scaler_init();
    progress = 4;
    struct surface s = surface(&first);
    bool ok = hdmi_on(HDMI_POWER, mode, &s);

    progress = 5;
    uint32_t before = scaler_frame_count();
    wait_us(500000);
    uint32_t frames = (scaler_frame_count() - before) & 0x3F;
    fw_log("screen: %s, %s, %u frames in half a second\n", mode->name,
           ok ? "started" : "something didn't respond", (unsigned)frames);
    uint32_t expected = video_mode_hz(mode) / 2;
    if (frames + 5 < expected || frames > expected + 5)
        return ok ? SCREEN_NO_FRAMES : SCREEN_NO_START;
    return 0;
}

uint32_t screen_pixel_hz(void) { return pixel_hz; }

void screen_set_pixel_hz(uint32_t hz)
{
    if (!released || !hz || hz > PIXEL_MAX_HZ || hz == pixel_hz)
        return;
    pixel_hz = pixel_clock_on(hz) ? hz : 0;
    hdmi_phy_drive();
}

void screen_release(void)
{
    if (!mode || released)
        return;
    /* The clocks and power stay on: Linux expects that, and may look at the registers first. */
    hdmi_off(HDMI_PICTURE);
    released = true;
    allocated = false;
}

static bool allocate(void)
{
    if (released)
        return false;
    wanted.whole_width = clamp(wanted.whole_width, wanted.width, 4096);
    if (wanted.whole_height < wanted.height)
        wanted.whole_height = wanted.height;
    if (wanted.whole_height > FB_SPACE / pitch(&wanted)) {
        fw_log("screen: %ux%u is too big\n", (unsigned)wanted.whole_width,
               (unsigned)wanted.whole_height);
        return false;
    }
    wanted.x = clamp(wanted.x, 0, wanted.whole_width - wanted.width) & ~1u;
    wanted.y = clamp(wanted.y, 0, wanted.whole_height - wanted.height);
    given = wanted;
    clear(&given);
    struct surface s = surface(&given);
    scaler_change(&s, mode->width, mode->height);
    return allocated = true;
}

bool screen_for_linux(bool splash, uint32_t depth, struct surface *s)
{
    if (!mode)
        return false;
    uint32_t w = clamp(wants.width ? wants.width : mode->width, 16, mode->width) & ~1u;
    uint32_t h = clamp(wants.height ? wants.height : mode->height, 16, mode->height);
    wanted = (struct layout){ w, h, w, h, 0, 0, depth };
    if (h > FB_SPACE / pitch(&wanted))
        wanted.depth = 16;
    if (h > FB_SPACE / pitch(&wanted)) {        /* there's always room for this */
        w = clamp(1280, 0, w);
        h = clamp(720, 0, h);
        wanted = (struct layout){ w, h, w, h, 0, 0, 16 };
    }
    if (!allocate())
        return false;
    if (splash)
        draw_splash(&given);
    *s = surface(&given);
    return true;
}

static void move(uint32_t x, uint32_t y)
{
    wanted.x = x;
    wanted.y = y;
    if (!allocated)
        return;
    given.x = clamp(x, 0, given.whole_width - given.width) & ~1u;
    given.y = clamp(y, 0, given.whole_height - given.height);
    struct surface s = surface(&given);
    scaler_change(&s, mode->width, mode->height);
}

static void wait_for_frame(void)
{
    uint32_t start = now_us(), frame = scaler_frame_count();
    while (scaler_frame_count() == frame && now_us() - start < 50000)
        ;
}

int screen_tag(uint32_t tag, volatile uint32_t *v, uint32_t words)
{
    uint32_t what = tag & 0xFFFF7FFF;       /* without "set" */
    bool pair = what == 0x00040001 || what == 0x00040003 || what == 0x00040004 ||
                what == 0x00040009;
    if (!mode)
        return -1;
    if (tag == 0x00048001)                  /* free it: the next allocation can still have it all */
        return 0;
    if (words < (pair ? 2 : 1))
        return -1;
    switch (tag) {
    case 0x00048003:                        /* set the size that shows */
        asked_width = v[0];
        asked_height = v[1];
        wanted.width = clamp(v[0], 16, mode->width) & ~1u;
        wanted.height = clamp(v[1], 16, mode->height);
        /* fall through */
    case 0x00040003:
        v[0] = wanted.width;
        v[1] = wanted.height;
        return 8;
    case 0x00048004:                        /* the size in memory */
        /* If it only wants what shows, that's what we made of it: a 4K screen's size wouldn't fit. */
        wanted.whole_width = v[0] == asked_width ? wanted.width : clamp(v[0], wanted.width, 4096);
        wanted.whole_height = v[1] == asked_height ? wanted.height :
                              clamp(v[1], wanted.height, FB_SPACE / pitch(&wanted));
        /* fall through */
    case 0x00040004:
        v[0] = wanted.whole_width;
        v[1] = wanted.whole_height;
        return 8;
    case 0x00048009:                        /* which part of it shows */
        move(v[0], v[1]);
        /* fall through */
    case 0x00040009:
        v[0] = allocated ? given.x : wanted.x;
        v[1] = allocated ? given.y : wanted.y;
        return 8;
    case 0x00048005:                        /* bits per pixel */
        wanted.depth = v[0] == 32 ? 32 : 16;
        /* fall through */
    case 0x00040005:
        v[0] = wanted.depth;
        return 4;
    case 0x00048006:
    case 0x00040006:
        v[0] = wanted.depth == 32 ? ORDER_BGR : ORDER_RGB;
        return 4;
    case 0x00040007:                        /* alpha: Linux doesn't use it, and nor do we */
    case 0x00048007:
        v[0] = 0;
        return 4;
    case 0x0004000A:                        /* overscan: none */
    case 0x0004800A:
        if (words < 4)
            return -1;
        v[0] = v[1] = v[2] = v[3] = 0;
        return 16;
    case 0x00040002:                        /* blank the screen, or not */
    case 0x00048002:
        blank = v[0] & 1;
        if (!released)
            hdmi_blank(blank);
        v[0] = blank;
        return 4;
    case 0x00040013:                        /* how many screens; which one the rest is about */
        v[0] = 1;
        return 4;
    case 0x00048013:
        v[0] = 0;
        return 4;
    case 0x00040016:                        /* which kind it is: HDMI */
        v[0] = 2;
        return 4;
    case 0x00040014:                        /* everything about it at once, after its number */
        if (words < 10)
            return -1;
        v[1] = v[5] = wanted.width;
        v[2] = v[6] = wanted.height;
        v[3] = wanted.depth;
        v[4] = pitch(&wanted);
        v[7] = v[8] = 0;
        v[9] = arm_ram | FB_ADDRESS;
        return 40;
    case 0x00048008:                        /* the pitch is ours to choose */
    case 0x00040008:
        v[0] = pitch(&wanted);
        return 4;
    case 0x00040001:                        /* allocate it */
        if (allocate()) {
            v[0] = arm_ram | FB_ADDRESS;
            v[1] = pitch(&given) * given.whole_height;
        } else {
            v[0] = v[1] = 0;
        }
        return 8;
    case 0x0004800E:                        /* wait for the next frame */
        wait_for_frame();
        v[0] = 0;
        return 4;
    default:
        return -1;
    }
}
