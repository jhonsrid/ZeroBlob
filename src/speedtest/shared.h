// SPDX-License-Identifier: GPL-2.0-only
/* Where the ARM tells the GPU how it's doing, which neither has in its caches. */
#ifndef SHARED_H
#define SHARED_H

#define SHARED_ADDRESS  0x200000u
#define SHARED          ((volatile uint32_t *)SHARED_ADDRESS)
/* SHARED_STEP is how far it's got: 1 to 10. SHARED_FAULT is which exception it had, from 1 (reset) to 8, and
 * the 4 after that are its return address and the CP15 registers that explain it. SHARED_ALLOWED is the register that allows floating point. */
enum { SHARED_STEP, SHARED_LOOPS, SHARED_WRONG, SHARED_KHZ, SHARED_ANSWER, SHARED_STOP, SHARED_STOPPED,
       SHARED_FAULT, SHARED_PC, SHARED_DFSR, SHARED_IFSR, SHARED_FAR, SHARED_ALLOWED,
       /* For drawing: where (0: don't), and the bytes from one row to the next; then how many times, and how
        * many microseconds the map and the sprites took in all. */
       SHARED_PAGE, SHARED_PITCH, SHARED_FRAMES, SHARED_MAP_US, SHARED_SPRITES_US, SHARED_WORDS };
#define SPRITES         800u            /* in each frame */
#define DRAW_WIDTH      1280u
#define DRAW_HEIGHT     720u
#define RIGHT_ANSWER    0xCBE0CE14u     /* see tests/test_speedtest.c */

#endif
