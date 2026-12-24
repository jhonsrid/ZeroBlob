// SPDX-License-Identifier: GPL-2.0-only
/*
 * What the ARM does in the speed test: with its caches, MMU and floating point on, as Linux would, it
 * works through more memory than its caches hold, and checks that it always gets the same answer.
 */
#include <stdint.h>
#include "shared.h"

#define TABLE       ((volatile uint32_t *)0x100000)     /* 16 KB */
#define WORK        ((uint32_t *)0x300000)
#define TIMER       (*(volatile uint32_t *)0x20003004)
#include "work.h"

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
        TABLE[i] = i << 20 | 0xC02 | (i == SHARED_ADDRESS >> 20 || i >= 512 ? 0x00 : 0x0C);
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

void arm_main(void)
{
    SHARED[SHARED_STEP] = 6;
    caches_on();
    __asm__ volatile("mcr p15, 0, %0, c15, c12, 0" : : "r"(5));    /* count cycles */
    SHARED[SHARED_STEP] = 10;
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
        if (SHARED[SHARED_STOP]) {          /* about to be reset: use nothing outside the ARM */
            SHARED[SHARED_STOPPED] = 1;
            __asm__ volatile("mcr p15, 0, %0, c7, c14, 0\n"     /* empty the data cache */
                             "mcr p15, 0, %0, c7, c10, 4\n"
                             "1: mcr p15, 0, %0, c7, c0, 4\n"   /* and sleep */
                             "b 1b" : : "r"(0));
        }
    }
}
