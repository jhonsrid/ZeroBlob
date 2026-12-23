// SPDX-License-Identifier: GPL-2.0-only
/* The green activity LED: how we report without a serial cable. */
#ifndef LED_H
#define LED_H

#include <stdbool.h>

void led_init(void);
void led(bool on);
bool led_is_on(void);
/* `count` short blinks, then dark. */
void led_blink(unsigned count);

/* Failures: this many blinks, over and over. RPIZeroMonitor itself uses 2 (it has no screen) and
 * 3 (it has crashed). */
enum failure {
    FAIL_RAM_START = 4,     /* the RAM or its controller didn't respond */
    FAIL_RAM_UNKNOWN = 5,   /* it did, but isn't a 512 MB chip */
    FAIL_RAM_TEST = 6,      /* it doesn't keep what's written */
    FAIL_CLOCK = 7,         /* the core's PLL */
    FAIL_EXCEPTION = 8,     /* our own code crashed */
    FAIL_CARD = 9,          /* no SD card, or no FAT partition */
    FAIL_KERNEL = 10,       /* no kernel.img, or it can't be read */
    FAIL_ARM = 11,          /* the ARM didn't start, or never asked for anything */
    FAIL_SCREEN = 13,       /* HDMI didn't start: enum screen_problem */
    FAIL_CACHE = 12,        /* the caches didn't finish emptying */
};
void fail(enum failure why) __attribute__((noreturn));
/* The same, then `where` long flashes, then `what` more. */
void fail_at(enum failure why, unsigned where, unsigned what) __attribute__((noreturn));

#endif
