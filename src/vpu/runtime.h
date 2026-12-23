// SPDX-License-Identifier: GPL-2.0-only
#ifndef RUNTIME_H
#define RUNTIME_H

#include <stdint.h>

/* Where each stage starts, given the processor's version. */
void stage_main(uint32_t version) __attribute__((noreturn));

/* How far the second stage has got, which the LED shows if it crashes: 1 PLLD, 2 the coloured bars,
 * 3 the scaler, 4 HDMI, 5 counting frames, 6 (before 1) the peripherals' power, 7 the ARM,
 * 8 serving its requests, 9 (before 7) the USB PHY, 10 (before 1) asking
 * the screen what it can show. */
extern unsigned progress;

void *memset(void *to, int c, unsigned long n);
void *memcpy(void *restrict to, const void *restrict from, unsigned long n);

#endif
