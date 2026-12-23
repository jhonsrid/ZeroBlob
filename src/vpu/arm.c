// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * From rpi-open-firmware (firmware/drivers/BCM2708ArmControl.cc and BCM2708PowerManagement.cc;
 * Copyright (C) 2016-2017 Authors of rpi-open-firmware) and lk-overlay (platform/bcm28xx/arm).
 */
#include "arm.h"
#include "cache.h"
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
#define ARM_ERRHALT     0x7E00B448
#define ARM_ID          0x7E00B44C
#define   ARM_ID_VALUE      0x364D5241u     /* "ARM6" */

#define PERIPHERALS     0x7E000000u
#define PERIPHERALS_AT  0x20                /* the ARM's 0x20000000 */

/* In RAM, under the kernel. */
#define TAGS            0x100u
#define MARKER          0x200u
#define ARM_WORKS       0x41524D21u

uint32_t arm_ram = ARM_RAM;

static uint32_t value(uint32_t reg) { return reg_read(reg) & 0xFFFFFF; }
static void set(uint32_t reg, uint32_t v) { reg_write(reg, PASSWORD | v); }

/* What the ARM runs first, at 0: it leaves two markers, for us to see that it works, times itself
 * against the system timer, passes on the machine type (BCM2708) and the tags' address, as Broadcom's firmware does, and goes to the
 * kernel. */
static void write_start_code(void)
{
    static const uint32_t code[] = {
        0xE59F3054,                         /* ldr r3, marker */
        0xE59F0054,                         /* ldr r0, word */
        0xE5830000,                         /* str r0, [r3]          the ARM works */
        0xE59F4050,                         /* ldr r4, timer */
        0xE5945000,                         /* ldr r5, [r4]          (a peripheral) */
        0xE5830004,                         /* str r0, [r3, #4]      so do the peripherals */
        0xE3A06005,                         /* mov r6, #5 */
        0xEE0F6F1C,                         /* mcr p15, 0, r6, c15, c12, 0   count its cycles */
        0xE5945000,                         /* ldr r5, [r4] */
        0xEE1F6F3C,                         /* mrc p15, 0, r6, c15, c12, 1 */
        0xE5947000,                         /* ldr r7, [r4]          for 10240 us */
        0xE0477005,                         /* sub r7, r7, r5 */
        0xE3570B0A,                         /* cmp r7, #10240 */
        0x3AFFFFFB,                         /* blo .-12 */
        0xEE1F8F3C,                         /* mrc p15, 0, r8, c15, c12, 1 */
        0xE0488006,                         /* sub r8, r8, r6 */
        0xE5837008,                         /* str r7, [r3, #8]      microseconds */
        0xE583800C,                         /* str r8, [r3, #12]     cycles */
        0xE3A00000,                         /* mov r0, #0 */
        0xEE0F0F1C,                         /* mcr p15, 0, r0, c15, c12, 0 */
        0xE59F1010,                         /* ldr r1, machine */
        0xE59F2010,                         /* ldr r2, tags */
        0xE59FF010,                         /* ldr pc, kernel */
        MARKER, ARM_WORKS, 0x20003004, 0xC42, TAGS, KERNEL_ADDRESS,
    };
    static const uint32_t tags[] = {
        2, 0x54410001,                      /* the start */
        4, 0x54410002, ARM_RAM_SIZE, 0,     /* memory */
        0, 0,
    };
    volatile uint32_t *ram = (volatile uint32_t *)RAM_UNCACHED;
    for (unsigned i = 0; i < sizeof code / 4; i++)
        ram[i] = code[i];
    for (unsigned i = 0; i < sizeof tags / 4; i++)
        ram[TAGS / 4 + i] = tags[i];
    for (unsigned i = 0; i < 4; i++)
        ram[MARKER / 4 + i] = 0;
}

static void map_memory(void)
{
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t bus = i == PERIPHERALS_AT ? PERIPHERALS : arm_ram | (i << 24) % RAM_SIZE;
        reg_write(ARM_TRANSLATE + i * 4, bus >> 21);
    }
}

/* What PLLB multiplies the crystal by, and the fraction, of 2^20. */
#define PLL_MULTIPLIER      0x3FFu
#define FULL_SPEED          72u
#define FULL_SPEED_FRACTION 961195u
#define HALF_SPEED          36u
#define HALF_SPEED_FRACTION 480597u

/* PLLB: 19.2 MHz * (72 + 961195/2^20) = 1400 MHz, / 2. Broadcom's firmware also runs a Zero at
 * 700 MHz, or 1 GHz when it's busy, which may need more voltage. */
static bool start_clock(void)
{
    set(A2W_XOSC_CTRL, value(A2W_XOSC_CTRL) | XOSC_PLLB);
    set(A2W_PLLB_FRAC, FULL_SPEED_FRACTION);
    set(A2W_PLLB_CTRL, FULL_SPEED | CTRL_PDIV_1);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST);
    set(CM_PLLB, PLL_DIGRST | PLL_ANARST | PLLB_HOLDARM);
    set(A2W_PLLB_ANA0 + 12, 0x100);
    set(A2W_PLLB_ANA0 + 8, 0);
    set(A2W_PLLB_ANA0 + 4, 0x140000);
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

/* Move PLLB itself, 19.2 MHz at a time, so that the clock never has a break or a short pulse in
 * it. (Changing the divider after it may have: the ARM's floating point stopped working.) */
static bool is_slow;
void arm_slow(bool slow)
{
    uint32_t control = value(A2W_PLLB_CTRL) & ~PLL_MULTIPLIER;
    uint32_t at = value(A2W_PLLB_CTRL) & PLL_MULTIPLIER;
    const uint32_t to = slow ? HALF_SPEED : FULL_SPEED;
    set(A2W_PLLB_FRAC, 0);
    wait_us(50);
    while (at != to) {
        at += at < to ? 1 : -1u;
        set(A2W_PLLB_CTRL, control | at);
        wait_us(50);
    }
    set(A2W_PLLB_FRAC, slow ? HALF_SPEED_FRACTION : FULL_SPEED_FRACTION);
    is_slow = slow;
    fw_log("arm: %s speed, lock %08x\n", slow ? "half" : "full", (unsigned)reg_read(CM_LOCK));
}
bool arm_is_slow(void) { return is_slow; }

unsigned arm_power_problem;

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
    set(PM_PROC, value(PM_PROC) | PM_ARM_RUN);
    wait_us(300);
    reg_clear(ARM_CONTROL1, C1_BRIDGE_STOP);
}

/* Has the ARM left this marker? */
static bool marked(uint32_t n)
{
    volatile uint32_t *m = (volatile uint32_t *)(arm_ram | (MARKER + n * 4));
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
    volatile uint32_t *m = (volatile uint32_t *)(arm_ram | MARKER);
    uint32_t start = now_us();
    while (!m[3])
        if (now_us() - start > 100000)
            return;
    uint32_t us = m[2], cycles = m[3];
    if (us)
        arm_measured_hz = (uint32_t)((uint64_t)cycles * 1000000 / us);
    fw_log("arm: %u cycles in %u us, %u Hz\n", (unsigned)cycles, (unsigned)us,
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

enum arm_result arm_start(void)
{
    if (reg_read(ARM_ID) != ARM_ID_VALUE)
        fw_log("arm: unexpected ID %08x\n", (unsigned)reg_read(ARM_ID));
    reg_set(ARM_CONTROL0, C0_BRESP2 | C0_PROTECTION | C0_SIZE_1GB |
                          C0_ALL_PERIPHERALS | C0_PRIORITIES);
    reg_set(ARM_CONTROL1, C1_PERIPHERALS_ON);
    if (!start_clock())
        return ARM_NO_CLOCK;
    arm_power_problem = power_domain_on(PM_PROC, PM_ARM_RUN);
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
    if (!marked(1))
        return ARM_NO_PERIPHERALS;
    read_speed();
    return ARM_OK;
}
