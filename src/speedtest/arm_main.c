// SPDX-License-Identifier: GPL-2.0-only
/*
 * What the ARM does in the speed test: with its caches, MMU and floating point on, as Linux would, it
 * works through more memory than its caches hold, and checks that it always gets the same answer. Then it draws
 * what RPIZeroMonitor's demo does, in the same way: a map, and round sprites of 32x32, 16 bits to a pixel.
 */
#include <stdint.h>
#include "shared.h"

#define TABLE       ((volatile uint32_t *)0x100000)     /* 16 KB */
#define WORK        ((uint32_t *)0x300000)
#define TIMER       (*(volatile uint32_t *)0x20003004)
#include "work.h"
#define LINE        ((uint32_t *)0x380000)              /* a row of the map */
#define BALL        ((uint16_t *)0x381000)
#define GPU_MEMORY  496u                                /* MB: write-through from here on, as in RPIZeroMonitor */

/* A step is noted at sp, which is SHARED too: the stack goes down from there. */
#define STEP(n) "    mov r1, #" #n "\n    str r1, [sp]\n"
__asm__(".section .text.start, \"ax\"\n.globl _start\n_start:\n"
        "    b 1f\n"
        "    .word faults\n"                          /* for the GPU, which sends exceptions there */
        "1:  mov sp, #0x200000\n"
        STEP(1)
        "    mrc p15, 0, r0, c1, c0, 2\n"               /* floating point: allow it, */
        "    orr r0, r0, #0xF00000\n"
        STEP(2)
        "    mcr p15, 0, r0, c1, c0, 2\n"
        STEP(3)
        "    mov r0, #0\n"
        "    mcr p15, 0, r0, c7, c5, 4\n"
        STEP(4)
        "    mrc p15, 0, r0, c1, c0, 2\n"
        "    str r0, [sp, #48]\n"                      /* was it allowed? */
        "    mov r0, #0x40000000\n"
        "    fmxr fpexc, r0\n"                          /* and turn it on */
        STEP(5)
        "    b arm_main\n"
        ".globl faults\nfaults:\n"
        "    mov r0, #1\n    b 1f\n"
        "    mov r0, #2\n    b 1f\n"
        "    mov r0, #3\n    b 1f\n"
        "    mov r0, #4\n    b 1f\n"
        "    mov r0, #5\n    b 1f\n"
        "    mov r0, #6\n    b 1f\n"
        "    mov r0, #7\n    b 1f\n"
        "    mov r0, #8\n"
        "1:  mov r1, #0x200000\n"
        "    str lr, [r1, #32]\n"
        "    mrc p15, 0, r2, c5, c0, 0\n"
        "    str r2, [r1, #36]\n"
        "    mrc p15, 0, r2, c5, c0, 1\n"
        "    str r2, [r1, #40]\n"
        "    mrc p15, 0, r2, c6, c0, 0\n"
        "    str r2, [r1, #44]\n"
        "    str r0, [r1, #28]\n"
        "2:  b 2b\n.text\n");
_Static_assert(SHARED_FAULT == 7 && SHARED_FAR == 11 && SHARED_ALLOWED == 12, "as above");

static void caches_on(void)
{
    SHARED[SHARED_STEP] = 7;
    for (uint32_t i = 0; i < 4096; i++)
        TABLE[i] = i << 20 | 0xC02 | (i == SHARED_ADDRESS >> 20 || i >= 512 ? 0x00 : i >= GPU_MEMORY ? 0x08 : 0x0C);
    SHARED[SHARED_STEP] = 8;
    uint32_t zero = 0, control;
    __asm__ volatile("mcr p15, 0, %0, c7, c7, 0\n"      /* nothing old in the caches */
                     "mcr p15, 0, %0, c8, c7, 0\n"      /* or the TLB */
                     "mcr p15, 0, %0, c7, c10, 4\n"
                     "mcr p15, 0, %1, c2, c0, 0\n"
                     "mcr p15, 0, %0, c2, c0, 2\n"
                     "mcr p15, 0, %2, c3, c0, 0\n" : : "r"(zero), "r"(0x100000), "r"(~0u));
    SHARED[SHARED_STEP] = 9;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(control));
    control |= 1u << 0 | 1u << 2 | 1u << 11 | 1u << 12; /* MMU, data, branch prediction, instructions */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0\nmcr p15, 0, %1, c7, c5, 4" : : "r"(control), "r"(zero));
}

static uint32_t cycles(void)
{
    uint32_t c;
    __asm__ volatile("mrc p15, 0, %0, c15, c12, 1" : "=r"(c));
    return c;
}

static void drain(void) { __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory"); }

/* n is a multiple of 32. */
static void burst(void *to, const void *from, uint32_t n)
{
    const uint8_t *end = (const uint8_t *)from + n;
    __asm__ volatile("1: ldmia %1!, {r2-r6, r8-r10}\n"
                     "   stmia %0!, {r2-r6, r8-r10}\n"
                     "   cmp %1, %2\n"
                     "   blo 1b" : "+r"(to), "+r"(from) : "r"(end)
                     : "r2", "r3", "r4", "r5", "r6", "r8", "r9", "r10", "cc", "memory");
}

/* The first solid pixel of each row of a ball; it's symmetrical. */
static uint32_t ball_start(uint32_t row)
{
    int32_t y = (int32_t)row * 2 - 31, x = 0;
    while ((x * 2 - 31) * (x * 2 - 31) + y * y > 32 * 32 - 32)
        x++;
    return (uint32_t)x;
}

static void draw(uint32_t page, uint32_t pitch)
{
    uint32_t start = TIMER;
    for (uint32_t y = 0; y < DRAW_HEIGHT; y++) {
        for (uint32_t tile = 0; tile < DRAW_WIDTH / 32; tile++)
            burst(LINE + tile * 16, BALL + y % 32 * 32, 64);
        burst((void *)(page + y * pitch), LINE, DRAW_WIDTH * 2);
    }
    drain();
    uint32_t middle = TIMER, random = 12345;
    uint32_t starts[32];
    for (uint32_t row = 0; row < 32; row++)
        starts[row] = ball_start(row);
    for (uint32_t i = 0; i < SPRITES; i++) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        uint32_t x = (random & 0xFFFF) % (DRAW_WIDTH - 32), y = (random >> 16) % (DRAW_HEIGHT - 32);
        for (uint32_t row = 0; row < 32; row++) {
            uint32_t n = 32 - starts[row] * 2;
            volatile uint16_t *to = (volatile uint16_t *)(page + (y + row) * pitch) + x + starts[row];
            const uint16_t *from = BALL + row * 32 + starts[row];
            if ((uint32_t)to & 2) {
                *to++ = *from++;
                n--;
            }
            /* Two pixels at a time, whichever way round they are in memory. */
            volatile uint32_t *words = (volatile uint32_t *)to;
            if ((uint32_t)from & 2) {
                const uint32_t *f = (const uint32_t *)(from - 1);
                uint32_t a = *f++;
                for (; n >= 2; n -= 2, from += 2) {
                    uint32_t b = *f++;
                    *words++ = a >> 16 | b << 16;
                    a = b;
                }
            } else {
                for (; n >= 2; n -= 2, from += 2)
                    *words++ = *(const uint32_t *)from;
            }
            if (n)
                *(volatile uint16_t *)words = *from;
        }
    }
    drain();
    uint32_t end = TIMER;
    SHARED[SHARED_MAP_US] += middle - start;
    SHARED[SHARED_SPRITES_US] += end - middle;
    SHARED[SHARED_FRAMES]++;
}

void arm_main(void)
{
    SHARED[SHARED_STEP] = 6;
    caches_on();
    __asm__ volatile("mcr p15, 0, %0, c15, c12, 0" : : "r"(5));    /* count cycles */
    SHARED[SHARED_STEP] = 10;
    for (uint32_t i = 0; i < 32 * 32; i++)
        BALL[i] = (uint16_t)(i * 37);
    for (;;) {
        uint32_t us = TIMER, c = cycles();
        uint32_t got = work();
        c = cycles() - c;
        us = TIMER - us;
        SHARED[SHARED_ANSWER] = got;
        if (got != RIGHT_ANSWER)
            SHARED[SHARED_WRONG]++;
        SHARED[SHARED_KHZ] = us ? (uint32_t)((uint64_t)c * 1000 / us) : 0;
        SHARED[SHARED_LOOPS]++;
        for (uint32_t i = 0; i < 8 && SHARED[SHARED_PAGE] && !SHARED[SHARED_STOP]; i++)
            draw(SHARED[SHARED_PAGE], SHARED[SHARED_PITCH]);
        if (SHARED[SHARED_STOP]) {          /* about to be reset: use nothing outside the ARM */
            SHARED[SHARED_STOPPED] = 1;
            __asm__ volatile("mcr p15, 0, %0, c7, c14, 0\n"     /* empty the data cache */
                             "mcr p15, 0, %0, c7, c10, 4\n"
                             "1: mcr p15, 0, %0, c7, c0, 4\n"   /* and sleep */
                             "b 1b" : : "r"(0));
        }
    }
}
