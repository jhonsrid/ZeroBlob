// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * From rpi-open-firmware (firmware/drivers/BCM2708ArmControl.cc and BCM2708PowerManagement.cc;
 * Copyright (C) 2016-2017 Authors of rpi-open-firmware) and lk-overlay (platform/bcm28xx/arm).
 */
#include "arm.h"
#include "boot.h"
#include "cache.h"
#include "chip.h"
#include "hw.h"
#include "led.h"
#include "power.h"
#include "sdram.h"

#define PASSWORD        0x5A000000u

#define PM_PROC         0x7E100110
#define   PM_ARM_RUN        (1u << 6)       /* 0 holds it in reset */

#define CM_PLLB         0x7E101170
#define   PLLB_LOADARM      (1u << 0)
#define   PLLB_HOLDARM      (1u << 1)
#define   PLL_ANARST        (1u << 8)
#define   PLL_DIGRST        (1u << 9)
#define CM_LOCK         0x7E101114
#define   LOCK_PLLB         (1u << 9)
#define CM_ARMCTL       0x7E1011B0
#define   ARMCTL_PLLB       4u
#define   ARMCTL_ENABLE     (1u << 4)
#define A2W_PLLB_DIG0   0x7E1020E0
#define A2W_PLLB_ANA0   0x7E1020F0
#define A2W_PLLB_CTRL   0x7E1021E0
#define   CTRL_PDIV_1       (1u << 12)
#define   CTRL_PRSTN        (1u << 17)
#define A2W_PLLB_FRAC   0x7E1022E0
#define A2W_PLLB_ARM    0x7E1023E0
#define A2W_XOSC_CTRL   0x7E102190
#define   XOSC_PLLB         (1u << 7)

#define ARM_CONTROL0    0x7E00B000
#define   C0_SIZE_1GB       0x0003u
#define   C0_BRESP_MASK     0x000Cu         /* how writes are acknowledged */
#define   C0_BRESP2         0x0008u
#define   C0_BOOT_HIGH      0x0010u         /* start at 0xFFFF0000, not 0 */
#define   C0_ALL_PERIPHERALS 0x0040u
#define   C0_PROTECTION     0xF000u         /* any mode may use the peripherals */
#define   C0_PRIORITIES     0xA5800000u     /* for its different kinds of access */
#define ARM_TRANSLATE   0x7E00B100          /* 64 entries, each for 16 MB of the ARM's addresses */
#define ARM_CONTROL1    0x7E00B440
#define   C1_PERIPHERALS_ON 0x0100u
#define   C1_BRIDGE_STOP    0x0200u
#define ARM_STATUS      0x7E00B444
#define   S_BRIDGE_STOPPED  (1u << 31)
#define ARM_ERRHALT     0x7E00B448
#define ARM_ID          0x7E00B44C
#define   ARM_ID_VALUE      0x364D5241u     /* "ARM6" */

#define PERIPHERALS     0x7E000000u
#define PERIPHERALS_AT  0x20                /* the ARM's 0x20000000 */

/* In the first page of RAM. */
#define PAGE            4096u
#define TAGS            0x100u
#define MARKER          0x200u
#define ARM_WORKS       0x41524D21u
/* Broadcom's "ARM stub" has places for us to fill in. */
#define STUB_MAGIC_AT   0xF0u
#define STUB_MAGIC      0x5AFE570Bu
#define STUB_TAGS_AT    0xF8u
#define STUB_KERNEL_AT  0xFCu
/* And in the last page of the ARM's: where it waits to go to the kernel, and the tags if there's a
 * stub where they usually are. */
#define LAST_PAGE       (boot.arm_size - PAGE)
#define WAIT_GO         7u                  /* words */
#define WAIT_TAGS       10u
#define WAIT_WHERE      11u
#define LAST_PAGE_TAGS  0x400u
#define MACHINE         0xC42u              /* BCM2708 */

uint32_t arm_ram = ARM_RAM;

#ifndef RAM_POINTER                         /* tests/test_arm.c has its own */
#define RAM_POINTER(view, address) ((volatile uint32_t *)((view) | (address)))
#endif
void *arm_memory(uint32_t address) { return (void *)RAM_POINTER(RAM_UNCACHED, address); }
void *boot_work_memory(uint32_t address) { return (void *)RAM_POINTER(ARM_RAM, address); }

static uint32_t value(uint32_t reg) { return reg_read(reg) & 0xFFFFFF; }
static void set(uint32_t reg, uint32_t v) { reg_write(reg, PASSWORD | v); }

/* What the ARM runs first, at 0: it leaves two markers, for us to see that it works, times itself
 * against the system timer, sees if its floating point works, and goes to the last page. There it waits, out of the way, while we put
 * back whatever belongs at 0. Then it passes on the machine type and the tags' address, as Broadcom's
 * firmware does, and goes to the kernel. */
static void write_start_code(void)
{
    static const uint32_t code[] = {
        0xEA000001,                         /* b 1f */
        0xE3A09002,                         /* mov r9, #2                         an undefined instruction comes here (4) */
        0xE1B0F00E,                         /* movs pc, lr */
        0xE59F3084,                         /* ldr r3, marker */
        0xE59F0084,                         /* ldr r0, word */
        0xE5830000,                         /* str r0, [r3]                       the ARM works */
        0xE59F4080,                         /* ldr r4, timer */
        0xE5945000,                         /* ldr r5, [r4]                       (a peripheral) */
        0xE5830004,                         /* str r0, [r3, #4]                   so do the peripherals */
        0xE3A09001,                         /* mov r9, #1 */
        0xEE118F50,                         /* mrc p15, 0, r8, c1, c0, 2          floating point: allow it, */
        0xE388160F,                         /* orr r1, r8, #0xF00000 */
        0xEE011F50,                         /* mcr p15, 0, r1, c1, c0, 2 */
        0xE3A00000,                         /* mov r0, #0 */
        0xEE070F95,                         /* mcr p15, 0, r0, c7, c5, 4 */
        0xE3A01101,                         /* mov r1, #0x40000000 */
        0xEEE81A10,                         /* fmxr fpexc, r1                     turn it on, */
        0xE2832020,                         /* add r2, r3, #32 */
        0xEC828B06,                         /* vstmia r2, {d8-d10}                and does it work? */
        0xEEE80A10,                         /* fmxr fpexc, r0                     off again, as an OS expects */
        0xEE018F50,                         /* mcr p15, 0, r8, c1, c0, 2 */
        0xEE070F95,                         /* mcr p15, 0, r0, c7, c5, 4 */
        0xE5839010,                         /* str r9, [r3, #16]                  1 if it works, 2 if not */
        0xE3A06005,                         /* mov r6, #5 */
        0xEE0F6F1C,                         /* mcr p15, 0, r6, c15, c12, 0        count its cycles */
        0xE5945000,                         /* ldr r5, [r4] */
        0xEE1F6F3C,                         /* mrc p15, 0, r6, c15, c12, 1 */
        0xE5947000,                         /* ldr r7, [r4]                       for 10240 us */
        0xE0477005,                         /* sub r7, r7, r5 */
        0xE3570B0A,                         /* cmp r7, #10240 */
        0x3AFFFFFB,                         /* blo 2b */
        0xEE1F8F3C,                         /* mrc p15, 0, r8, c15, c12, 1 */
        0xE0488006,                         /* sub r8, r8, r6 */
        0xE5837008,                         /* str r7, [r3, #8]                   microseconds */
        0xE583800C,                         /* str r8, [r3, #12]                  cycles */
        0xE3A00000,                         /* mov r0, #0 */
        0xEE0F0F1C,                         /* mcr p15, 0, r0, c15, c12, 0 */
        0xE59FF008,                         /* ldr pc, last */
        MARKER, ARM_WORKS, 0x20003004,
    };
    static const uint32_t wait[] = {
        0xE59F3014,                         /* ldr r3, go */
        0xE3530000,                         /* cmp r3, #0 */
        0x0AFFFFFC,                         /* beq .-8 */
        0xE59F000C,                         /* ldr r0, zero */
        0xE59F100C,                         /* ldr r1, machine */
        0xE59F200C,                         /* ldr r2, tags */
        0xE59FF00C,                         /* ldr pc, where */
        0, 0, MACHINE, 0, 0,                /* from WAIT_GO */
    };
    volatile uint32_t *ram = RAM_POINTER(RAM_UNCACHED, 0);
    for (unsigned i = 0; i < sizeof code / 4; i++)
        ram[i] = code[i];
    ram[sizeof code / 4] = LAST_PAGE;
    for (unsigned i = 0; i < sizeof wait / 4; i++)
        ram[LAST_PAGE / 4 + i] = wait[i];
    for (unsigned i = 0; i < 5; i++)
        ram[MARKER / 4 + i] = 0;
}

/* The kernel or stub's part of the first page, which we use first. */
static uint32_t first_page[PAGE / 4];
static bool first_page_used;

static void keep_first_page(void)
{
    first_page_used = boot.stub || boot.kernel < PAGE;
    for (uint32_t i = 0; i < PAGE / 4 && first_page_used; i++)
        first_page[i] = *RAM_POINTER(RAM_UNCACHED, i * 4);
}

static void write_tags(volatile uint32_t *to)
{
    const uint32_t start[] = {
        2, 0x54410001,
        4, 0x54410002, boot.arm_size, 0,                    /* memory */
        4, 0x54410006, chip_serial(), 0,
        3, 0x54410007, chip_revision(),
    };
    for (unsigned i = 0; i < sizeof start / 4; i++)
        *to++ = start[i];
    if (boot.initrd_size) {
        *to++ = 4;
        *to++ = 0x54420005;
        *to++ = boot.initrd;
        *to++ = boot.initrd_size;
    }
    if (boot.command_line[0]) {
        uint32_t length = 1;
        while (boot.command_line[length - 1])
            length++;
        uint32_t words = (length + 3) / 4;
        *to++ = 2 + words;
        *to++ = 0x54410009;
        for (uint32_t i = 0; i < words; i++) {
            uint32_t w = 0;
            for (uint32_t j = 0; j < 4 && i * 4 + j < length; j++)
                w |= (uint32_t)(uint8_t)boot.command_line[i * 4 + j] << j * 8;
            *to++ = w;
        }
    }
    *to++ = 0;
    *to++ = 0;
}

/* It's waiting in the last page: put everything in place, and let it go. This is all through its
 * own view of RAM. */
static void go_to_kernel(void)
{
    volatile uint32_t *ram = RAM_POINTER(arm_ram, 0);
    volatile uint32_t *last = ram + LAST_PAGE / 4;
    for (uint32_t i = 0; i < PAGE / 4 && first_page_used; i++)
        ram[i] = first_page[i];
    uint32_t tags = boot.tree;
    if (!tags && boot.tags) {
        tags = boot.stub ? LAST_PAGE + LAST_PAGE_TAGS : TAGS;
        write_tags(ram + tags / 4);
    }
    if (boot.stub && ram[STUB_MAGIC_AT / 4] == STUB_MAGIC) {
        ram[STUB_TAGS_AT / 4] = tags;
        ram[STUB_KERNEL_AT / 4] = boot.kernel;
    }
    last[WAIT_TAGS] = tags;
    last[WAIT_WHERE] = boot.stub ? 0 : boot.kernel;
    (void)last[WAIT_WHERE];                 /* they've been written before this is */
    last[WAIT_GO] = 1;
}

static void map_memory(void)
{
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t bus = i == PERIPHERALS_AT ? PERIPHERALS : arm_ram | (i << 24) % RAM_SIZE;
        reg_write(ARM_TRANSLATE + i * 4, bus >> 21);
    }
}

/* PLLB is the crystal * its multiplier, which has 20 fraction bits; and the ARM's clock is half of
 * that. Above 1750 MHz the multiplier can't keep up, so there's a prescaler, which doubles it: then 1 GHz
 * is 52.083, as it is with Broadcom's firmware. Whether it's used is settled before the ARM starts. */
#define PLL_MULTIPLIER      0x3FFu
#define PLL_FRACTION        0xFFFFFu
#define ANA1_PRESCALER      (1u << 14)
#define ARM_STEP_HZ         9600000u        /* one more in the multiplier, without the prescaler */
#define PLAIN_MOST_HZ       875000000u
static bool prescaled;
static uint32_t first_speed = ARM_START_HZ;
void arm_allow(uint32_t most, uint32_t first)
{
    prescaled = most > PLAIN_MOST_HZ;
    first_speed = first;
}
static uint32_t multiplier_for(uint32_t hz)
{
    return (uint32_t)(((uint64_t)hz << 20) / (prescaled ? ARM_STEP_HZ * 2 : ARM_STEP_HZ));
}

static bool start_clock(void)
{
    set(A2W_XOSC_CTRL, value(A2W_XOSC_CTRL) | XOSC_PLLB);
    const uint32_t multiplier = multiplier_for(ARM_START_HZ);
    set(A2W_PLLB_FRAC, multiplier & PLL_FRACTION);
    set(A2W_PLLB_CTRL, multiplier >> 20 | CTRL_PDIV_1);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST | PLLB_HOLDARM);
    set(A2W_PLLB_ANA0 + 12, 0x100);
    set(A2W_PLLB_ANA0 + 8, 0);
    set(A2W_PLLB_ANA0 + 4, 0x140000 | (prescaled ? ANA1_PRESCALER : 0));
    set(A2W_PLLB_ANA0, 0);

    set(CM_PLLB, 0xAA);                     /* hold every output */
    uint32_t dig[4];
    for (uint32_t i = 0; i < 4; i++)
        dig[i] = value(A2W_PLLB_DIG0 + i * 4);
    set(A2W_PLLB_DIG0 + 12, dig[3]);
    set(A2W_PLLB_DIG0 + 8, dig[2] & 0xEFFBFE);
    set(A2W_PLLB_DIG0 + 4, dig[1] & ~(1u << 14));
    set(A2W_PLLB_DIG0, dig[0]);
    set(A2W_PLLB_CTRL, value(A2W_PLLB_CTRL) | CTRL_PRSTN);
    set(A2W_PLLB_DIG0 + 12, dig[3] | 0x42);
    set(A2W_PLLB_DIG0 + 8, dig[2]);
    set(A2W_PLLB_DIG0 + 4, dig[1]);
    set(A2W_PLLB_DIG0, dig[0]);

    set(A2W_PLLB_ARM, 2);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST | PLLB_HOLDARM | PLLB_LOADARM);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST | PLLB_HOLDARM);
    set(CM_PLLB, 0);
    if (!reg_wait(CM_LOCK, LOCK_PLLB, LOCK_PLLB, 100000)) {
        fw_log("arm: PLLB didn't lock (%08x)\n", (unsigned)reg_read(CM_LOCK));
        return false;
    }
    set(CM_ARMCTL, ARMCTL_PLLB | ARMCTL_ENABLE);
    return true;
}

/* Move PLLB itself, a step at a time, so that the clock never has a break or a short pulse in
 * it. (Changing the divider after it may have: the ARM's floating point stopped working.) */
static uint32_t speed = ARM_START_HZ;
void arm_speed(uint32_t hz)
{
    const uint32_t control = value(A2W_PLLB_CTRL) & ~PLL_MULTIPLIER;
    uint32_t at = value(A2W_PLLB_CTRL) & PLL_MULTIPLIER;
    const uint32_t to = multiplier_for(hz);
    set(A2W_PLLB_FRAC, 0);
    wait_us(50);
    while (at != to >> 20) {
        at += at < to >> 20 ? 1 : -1u;
        set(A2W_PLLB_CTRL, control | at);
        wait_us(50);
    }
    set(A2W_PLLB_FRAC, to & PLL_FRACTION);
    wait_us(50);
    speed = hz;
    fw_log("arm: %u Hz, lock %08x\n", (unsigned)hz, (unsigned)reg_read(CM_LOCK));
}
uint32_t arm_hz(void) { return speed; }

unsigned arm_power_problem;

/* How the ARM's writes are acknowledged, once it runs: C0_BRESP_MASK's bits. The steps below end with 0, as in
 * rpi-open-firmware. Only the speed test changes this. */
static uint32_t write_responses;

/* Let it run. It stops at once, waiting for the bridge between its bus and ours; that has to be
 * stepped through these settings before it's opened. Nobody has written down why. */
static void open_bridge(void)
{
    static const uint8_t steps[] = {
        0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x1C, 0x18, 0x1C, 0x18, 0x00,
        0x10, 0x14, 0x10, 0x1C, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x00,
        0x10, 0x14, 0x10, 0x1C, 0x18, 0x1C, 0x10, 0x14, 0x18, 0x1C, 0x10, 0x14, 0x10, 0x00,
        0x10, 0x14, 0x18, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x00,
        0x10, 0x14, 0x18, 0x14, 0x18, 0x14, 0x10, 0x14, 0x10, 0x14, 0x10, 0x14, 0x18, 0x00,
    };
    /* The steps set this, which doesn't matter once it's running. */
    reg_clear(ARM_CONTROL0, C0_BOOT_HIGH);
    set(PM_PROC, value(PM_PROC) | PM_ARM_RUN);
    wait_us(300);
    for (unsigned i = 0; i < sizeof steps; i++) {
        reg_write(ARM_CONTROL0, (reg_read(ARM_CONTROL0) & ~C0_BRESP_MASK) | steps[i]);
        wait_us(30);
    }
    if (write_responses)
        reg_write(ARM_CONTROL0, (reg_read(ARM_CONTROL0) & ~C0_BRESP_MASK) | write_responses);
    set(PM_PROC, value(PM_PROC) | PM_ARM_RUN);
    wait_us(300);
    reg_clear(ARM_CONTROL1, C1_BRIDGE_STOP);
}

/* Has the ARM left this marker? */
static bool marked(uint32_t n)
{
    volatile uint32_t *m = RAM_POINTER(arm_ram, MARKER + n * 4);
    uint32_t start = now_us();
    while (*m != ARM_WORKS)
        if (now_us() - start > 100000)
            return false;
    return true;
}

uint32_t arm_measured_hz;

/* How fast it found that it runs. */
static void read_speed(void)
{
    volatile uint32_t *m = RAM_POINTER(arm_ram, MARKER);
    uint32_t start = now_us();
    while (!m[3])
        if (now_us() - start > 100000)
            return;
    uint32_t us = m[2], cycles = m[3];
    if (us)
        arm_measured_hz = (uint32_t)((uint64_t)cycles * 1000000 / us * ARM_START_HZ / speed);
    fw_log("arm: %u cycles in %u us, %u Hz (as if at the usual speed)\n", (unsigned)cycles, (unsigned)us,
           (unsigned)arm_measured_hz);
}

static bool run(void)
{
    write_start_code();
    map_memory();
    open_bridge();
    bool ran = marked(0);
    fw_log("arm: %s, RAM at %08x (control %08x %08x, errors %08x, power %08x)\n",
           ran ? "running" : "didn't run", (unsigned)arm_ram, (unsigned)reg_read(ARM_CONTROL0),
           (unsigned)reg_read(ARM_CONTROL1), (unsigned)reg_read(ARM_ERRHALT),
           (unsigned)reg_read(PM_PROC));
    return ran;
}

/* On the real Zero, floating point doesn't work after about 1 reset in 25: the first instruction that uses
 * it is undefined, though it's allowed and turned on. Another reset puts it right. Call this after
 * read_speed, which waits for the ARM to have found out. */
#define MOST_RESETS     20
static uint32_t resets;
static bool float_works(void) { return *RAM_POINTER(arm_ram, MARKER + 16) == 1; }

/* Hold the ARM in reset, when nothing of its is on its way to or from memory. */
static void hold_in_reset(void)
{
    reg_set(ARM_CONTROL1, C1_BRIDGE_STOP);
    if (!reg_wait(ARM_STATUS, S_BRIDGE_STOPPED, S_BRIDGE_STOPPED, 100000))
        fw_log("arm: its bus is still busy (%08x)\n", (unsigned)reg_read(ARM_STATUS));
    set(PM_PROC, value(PM_PROC) & ~PM_ARM_RUN);
    wait_us(1000);
    cache_flush();                          /* the start code is written past the cache */
}

/* After run: until floating point works, too. */
static bool run_until_float_works(void)
{
    for (resets = 0; ; resets++) {
        if (!marked(1))
            return false;
        read_speed();
        if (float_works())
            return true;
        fw_log("arm: floating point doesn't work, after %u more resets\n", (unsigned)resets);
        if (resets == MOST_RESETS)          /* not every OS needs it */
            return true;
        hold_in_reset();
        if (!run())
            return false;
    }
}

enum arm_result arm_start(void)
{
    if (reg_read(ARM_ID) != ARM_ID_VALUE)
        fw_log("arm: unexpected ID %08x\n", (unsigned)reg_read(ARM_ID));
    reg_set(ARM_CONTROL0, C0_BRESP2 | C0_PROTECTION | C0_SIZE_1GB |
                          C0_ALL_PERIPHERALS | C0_PRIORITIES);
    reg_set(ARM_CONTROL1, C1_PERIPHERALS_ON);
    /* Before its clock: with that running, and faster the more so, the power takes more current to come on. */
    arm_power_problem = power_domain_on(PM_PROC, PM_ARM_RUN);
    if (!start_clock())
        return ARM_NO_CLOCK;
    if (first_speed != ARM_START_HZ)
        arm_speed(first_speed);
    keep_first_page();
    if (!run()) {
        /* Again with its RAM uncached, as in lk-overlay, to find out if that's why. */
        set(PM_PROC, value(PM_PROC) & ~PM_ARM_RUN);
        reg_set(ARM_CONTROL1, C1_BRIDGE_STOP);
        wait_us(1000);
        cache_flush();
        for (int i = 0; i < 5; i++) {
            led(true);
            wait_us(2000000);
            led(false);
            wait_us(1000000);
        }
        arm_ram = RAM_UNCACHED;
        if (!run())
            return arm_power_problem ? ARM_NO_POWER : ARM_NEVER_RAN;
    }
    if (!run_until_float_works())
        return ARM_NO_PERIPHERALS;
    go_to_kernel();
    return ARM_OK;
}
