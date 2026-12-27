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

static void draw_bars(const struct layout *l, bool black)
{
    static const uint32_t colours[8] = {
        0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000,
    };
    const uint32_t words = l->depth == 32 ? l->width : l->width / 2, edge_words = l->depth == 32 ? 2 : 1;
    for (uint32_t y = 0; y < l->height; y++) {
        volatile uint32_t *row = memory() + y * pitch(l) / 4;
        for (uint32_t x = 0; x < words; x++) {
            /* Within a white line at the very edge, to see if any is cut off. */
            bool edge = y < 2 || y >= l->height - 2 || x < edge_words || x >= words - edge_words;
            uint32_t c = black ? 0 : edge ? 0xFFFFFF : colours[x * 8 / words];
            if (l->depth == 16) {           /* each part is all or nothing */
                c = (c & 0xF80000) >> 8 | (c & 0xFC00) >> 5 | (c & 0xF8) >> 3;
                c |= c << 16;
            }
            row[x] = c;
        }
    }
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
    const struct layout bars = { w, h, w, h, 0, 0, 16 };
    progress = 2;
    draw_bars(&bars, !splash);
    progress = 3;
    scaler_init();
    progress = 4;
    struct surface s = surface(&bars);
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
    volatile uint32_t *p = memory();
    for (uint32_t i = 0, n = pitch(&given) / 4 * given.whole_height; i < n; i++)
        p[i] = 0;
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
        draw_bars(&given, false);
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
        wanted.width = clamp(v[0], 16, mode->width) & ~1u;
        wanted.height = clamp(v[1], 16, mode->height);
        /* fall through */
    case 0x00040003:
        v[0] = wanted.width;
        v[1] = wanted.height;
        return 8;
    case 0x00048004:                        /* the size in memory */
        wanted.whole_width = clamp(v[0], wanted.width, 4096);
        wanted.whole_height = clamp(v[1], wanted.height, FB_SPACE / pitch(&wanted));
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
