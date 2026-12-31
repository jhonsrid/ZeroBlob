// SPDX-License-Identifier: GPL-2.0-only
/* The screen: HDMI output, and the framebuffer that the OS asks for. */
#ifndef SCREEN_H
#define SCREEN_H

#include <stdbool.h>
#include <stdint.h>

/* Turn HDMI on, in the mode that suits the screen (1080p if it doesn't say), with a splash of colour (or black) until there's a framebuffer. Returns 0, or what's
 * wrong: */
enum screen_problem {
    SCREEN_NO_PLL = 1,          /* PLLD didn't lock */
    SCREEN_NO_START = 2,        /* HDMI didn't start, and no frames are being sent */
    SCREEN_NO_POWER = 4,        /* what peripherals_power_on turns on */
    SCREEN_NO_FRAMES = 3,       /* it said that it did, but far too few frames are being sent */
};
enum screen_problem screen_on(bool splash);

/* What config.txt says, before screen_on. All 0 but for most_khz is as without it. */
struct video_mode;
struct screen_wants {
    const struct video_mode *mode;          /* this one, whatever the screen says */
    const uint8_t *edid;                    /* what it says, in place of asking it */
    unsigned edid_blocks;
    bool no_edid;                           /* don't ask it */
    bool off;                               /* there's no screen: then there's no framebuffer either */
    uint32_t most_khz;                      /* the fastest pixel clock to choose */
    uint32_t width, height;                 /* Linux's framebuffer, stretched to fill the screen; or 0 */
};
void screen_want(const struct screen_wants *w);

/* Give Linux a framebuffer from the start, as big as the screen and with this many bits to a pixel if
 * there's room. After screen_on. */
struct surface;
bool screen_for_linux(bool splash, uint32_t depth, struct surface *s);
/* A block of what the screen says about itself, or 0. */
const uint8_t *screen_edid(uint32_t block);

/* The display is Linux's from now on: stop the picture, and never touch it again but for the clock. */
void screen_release(void);
uint32_t screen_pixel_hz(void);
/* Only after screen_release. If it's impossible, nothing changes. */
void screen_set_pixel_hz(uint32_t hz);

/* Answer a mailbox tag about the framebuffer: its length in bytes, or -1 if it isn't one. */
int screen_tag(uint32_t tag, volatile uint32_t *v, uint32_t words);

#endif
