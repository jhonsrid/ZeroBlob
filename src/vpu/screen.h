// SPDX-License-Identifier: GPL-2.0-only
/* The screen: HDMI output, and the framebuffer that the OS asks for. */
#ifndef SCREEN_H
#define SCREEN_H

#include <stdint.h>

/* Turn HDMI on, in the mode that suits the screen (1080p if it doesn't say), with coloured bars until there's a framebuffer. Returns 0, or what's
 * wrong: */
enum screen_problem {
    SCREEN_NO_PLL = 1,          /* PLLD didn't lock */
    SCREEN_NO_START = 2,        /* HDMI didn't start, and no frames are being sent */
    SCREEN_NO_POWER = 4,        /* what peripherals_power_on turns on */
    SCREEN_NO_FRAMES = 3,       /* it said that it did, but far too few frames are being sent */
};
enum screen_problem screen_on(void);

uint32_t screen_pixel_hz(void);

/* Answer a mailbox tag about the framebuffer: its length in bytes, or -1 if it isn't one. */
int screen_tag(uint32_t tag, volatile uint32_t *v, uint32_t words);

#endif
