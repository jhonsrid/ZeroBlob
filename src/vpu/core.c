// SPDX-License-Identifier: GPL-2.0-only
/*
 * The core clock's set-up is from rpi-open-firmware, firmware/romstage.c (GPL-2.0-or-later,
 * Copyright 2016-2017 Authors of rpi-open-firmware).
 */
#include "core.h"
#include "hw.h"

#define PASSWORD        0x5A000000u
#define CM_VPUCTL       0x7E101008
#define CM_VPUDIV       0x7E10100C
#define CM_TIMERCTL     0x7E1010E8
#define CM_TIMERDIV     0x7E1010EC
#define   SRC_CRYSTAL       1u
#define   SRC_PLLC_CORE0    5u      /* for the core; for peripherals 5 is PLLC's PER, which is off */
#define   SRC_PLLD_PER      6u      /* for peripherals */
#define   CM_ENABLE         (1u << 4)
#define   CM_GATE           (1u << 6)
#define   CM_BUSY           (1u << 7)
#define   CM_FRAC           (1u << 9)
#define CM_EMMCCTL      0x7E1011C0
#define CM_EMMCDIV      0x7E1011C4
#define CM_PLLC         0x7E101108
#define   PLLC_LOADCORE0    (1u << 0)
#define   PLLC_HOLDCORE0    (1u << 1)
#define   PLLC_HOLDCORE1    (1u << 3)
#define   PLLC_HOLDCORE2    (1u << 5)
#define   PLLC_HOLDPER      (1u << 7)
#define CM_PLLD         0x7E10110C
#define   PLLD_HOLDDSI0     (1u << 1)
#define   PLLD_HOLDDSI1     (1u << 3)
#define   PLLD_HOLDCORE     (1u << 5)
#define   PLLD_LOADPER      (1u << 6)
#define   PLLD_HOLDPER      (1u << 7)
#define   PLL_DIGRST        (1u << 9)
#define CM_LOCK         0x7E101114
#define   LOCK_PLLC         (1u << 10)
#define   LOCK_PLLD         (1u << 11)
#define   LOCK_PLLA         (1u << 8)
#define CM_PLLA         0x7E101104
#define   PLLA_HOLDDSI0     (1u << 1)
#define   PLLA_HOLDCCP2     (1u << 3)
#define   PLLA_LOADCORE     (1u << 4)
#define   PLLA_HOLDCORE     (1u << 5)
#define   PLLA_HOLDPER      (1u << 7)
#define A2W_PLLA_DIG0   0x7E102000
#define A2W_PLLA_ANA0   0x7E102010
#define A2W_PLLA_CTRL   0x7E102100
#define A2W_PLLA_FRAC   0x7E102200
#define A2W_PLLA_CORE   0x7E102400
#define A2W_PLLC_DIG0   0x7E102020
#define A2W_PLLC_ANA0   0x7E102030
#define A2W_PLLC_CTRL   0x7E102120
#define   CTRL_PDIV_1       (1u << 12)
#define   CTRL_PRSTN        (1u << 17)
#define A2W_PLLC_FRAC   0x7E102220
#define A2W_PLLC_CORE0  0x7E102620
#define A2W_PLLD_DIG0   0x7E102040
#define A2W_PLLD_ANA0   0x7E102050
#define A2W_PLLD_CTRL   0x7E102140
#define A2W_PLLD_FRAC   0x7E102240
#define A2W_PLLD_PER    0x7E102540
#define A2W_XOSC_CTRL   0x7E102190
#define   XOSC_PLLC         (1u << 0)
#define   XOSC_PLLD         (1u << 5)
#define   XOSC_PLLA         (1u << 6)

static void set(uint32_t reg, uint32_t v) { reg_write(reg, PASSWORD | v); }

static void set4(uint32_t reg, uint32_t v3, uint32_t v2, uint32_t v1, uint32_t v0)
{
    set(reg + 12, v3);
    set(reg + 8, v2);
    set(reg + 4, v1);
    set(reg, v0);
}

void timer_init(void)
{
    /* 19.2 MHz / 19.2, as Broadcom's firmware does; it wants the clock stopped to change it. */
    if ((reg_read(CM_TIMERCTL) & (CM_ENABLE | 0xF)) == (CM_ENABLE | SRC_CRYSTAL) &&
        reg_read(CM_TIMERDIV) == 0x13333)
        return;
    set(CM_TIMERCTL, CM_FRAC | SRC_CRYSTAL);
    for (volatile int i = 0; i < 1000 && reg_read(CM_TIMERCTL) & CM_BUSY; i++)
        ;                                       /* no timer to time this with */
    set(CM_TIMERDIV, 0x13333);
    set(CM_TIMERCTL, CM_FRAC | SRC_CRYSTAL | CM_ENABLE);
}

struct pll {
    const char *name;
    uint32_t cm, dig0, ana0, ctrl, frac;
    uint32_t crystal, lock, hold;           /* its bits in A2W_XOSC_CTRL, CM_LOCK and `cm` */
};

/* Start a PLL at 19.2 MHz * (52 + 87380/2^20) * 2 (a prescaler) = 2000 MHz, outputs held. */
static bool pll_start(const struct pll *p)
{
    const uint32_t multiplier = 52;

    set(A2W_XOSC_CTRL, (reg_read(A2W_XOSC_CTRL) & 0xFFFFFF) | p->crystal);
    set(p->frac, 87380);
    set(p->ctrl, multiplier | CTRL_PDIV_1);
    set4(p->ana0, 0x100, 0, 0x144000, 0);
    set(p->cm, PLL_DIGRST);
    set(p->cm, PLL_DIGRST | p->hold);

    set4(p->dig0, 0, 0x400000, 5, multiplier | 0x555000);
    set(p->ctrl, multiplier | CTRL_PDIV_1 | CTRL_PRSTN);
    set4(p->dig0, 0x42, 0x500401, 0x4005, multiplier | 0x555000);

    if (reg_wait(CM_LOCK, p->lock, p->lock, 100000))
        return true;
    fw_log("core: %s didn't lock (%08x)\n", p->name, (unsigned)reg_read(CM_LOCK));
    return false;
}

bool core_fast(void)
{
    const uint32_t hold = PLL_DIGRST | PLLC_HOLDPER | PLLC_HOLDCORE2 | PLLC_HOLDCORE1;
    static const struct pll pllc = {
        "PLLC", CM_PLLC, A2W_PLLC_DIG0, A2W_PLLC_ANA0, A2W_PLLC_CTRL, A2W_PLLC_FRAC,
        XOSC_PLLC, LOCK_PLLC, PLLC_HOLDPER | PLLC_HOLDCORE2 | PLLC_HOLDCORE1 | PLLC_HOLDCORE0,
    };
    if (!pll_start(&pllc))
        return false;
    set(A2W_PLLC_CORE0, 2);
    set(CM_PLLC, hold | PLLC_HOLDCORE0 | PLLC_LOADCORE0);
    set(CM_PLLC, hold | PLLC_HOLDCORE0);
    set(CM_PLLC, PLL_DIGRST | PLLC_HOLDCORE2 | PLLC_HOLDCORE1);

    /* Over to it, by way of the crystal: 1000 MHz / 4. */
    set(CM_VPUCTL, CM_FRAC | CM_GATE | SRC_CRYSTAL);
    set(CM_VPUDIV, 4u << 12);
    set(CM_VPUCTL, CM_GATE | SRC_PLLC_CORE0);
    set(CM_VPUCTL, CM_GATE | SRC_PLLC_CORE0 | CM_ENABLE);
    return true;
}

uint32_t core_hz = CORE_START_HZ, core_pll_hz = 1000000000;
#define CORE_PLL_MOST_HZ    1200000000u     /* what Broadcom's firmware has, for 400 MHz */
#define CORE_PLL_STEP_HZ    19200000u       /* one more in the multiplier: crystal * 2 (prescaler) / 2 */

/* Change PLLC while it runs. Nothing may be using it. */
static bool set_pllc(uint32_t hz)
{
    const uint32_t multiplier = (uint32_t)(((uint64_t)hz << 20) / CORE_PLL_STEP_HZ);
    set(A2W_PLLC_FRAC, multiplier & 0xFFFFF);
    set(A2W_PLLC_CTRL, (reg_read(A2W_PLLC_CTRL) & 0xFFFFFF & ~0x3FFu) | multiplier >> 20);
    wait_us(200);
    return reg_wait(CM_LOCK, LOCK_PLLC, LOCK_PLLC, 100000);
}

bool core_speed(uint32_t hz)
{
    uint32_t divider = CORE_PLL_MOST_HZ / hz;
    /* On the crystal meanwhile, as in core_fast. */
    set(CM_VPUCTL, CM_FRAC | CM_GATE | SRC_CRYSTAL);
    bool ok = set_pllc(hz * divider);
    if (ok) {
        core_hz = hz;
        core_pll_hz = hz * divider;
        set(CM_VPUDIV, divider << 12);
    } else {
        set_pllc(core_pll_hz);
    }
    set(CM_VPUCTL, CM_GATE | SRC_PLLC_CORE0);
    set(CM_VPUCTL, CM_GATE | SRC_PLLC_CORE0 | CM_ENABLE);
    fw_log("core: %u Hz%s\n", (unsigned)core_hz, ok ? "" : ", as PLLC didn't lock for more");
    return ok;
}

bool emmc_clock_on(void)
{
    set(CM_EMMCCTL, SRC_PLLD_PER);
    reg_wait(CM_EMMCCTL, CM_BUSY, 0, 1000);
    set(CM_EMMCDIV, 5u << 12);                  /* 500 MHz / 5 */
    set(CM_EMMCCTL, SRC_PLLD_PER | CM_ENABLE);
    bool running = reg_wait(CM_EMMCCTL, CM_BUSY, CM_BUSY, 1000);
    fw_log("EMMC clock: %08x%s\n", (unsigned)reg_read(CM_EMMCCTL), running ? "" : ", not running");
    return running;
}

bool peripheral_pll_on(void)
{
    const uint32_t hold = PLL_DIGRST | PLLD_HOLDCORE | PLLD_HOLDDSI1 | PLLD_HOLDDSI0;
    static const struct pll plld = {
        "PLLD", CM_PLLD, A2W_PLLD_DIG0, A2W_PLLD_ANA0, A2W_PLLD_CTRL, A2W_PLLD_FRAC,
        XOSC_PLLD, LOCK_PLLD, PLLD_HOLDPER | PLLD_HOLDCORE | PLLD_HOLDDSI1 | PLLD_HOLDDSI0,
    };
    if (!pll_start(&plld))
        return false;
    set(A2W_PLLD_PER, 4);
    set(CM_PLLD, hold | PLLD_HOLDPER | PLLD_LOADPER);
    set(CM_PLLD, hold | PLLD_HOLDPER);
    set(CM_PLLD, hold);
    return true;
}

bool spare_pll_on(void)
{
    const uint32_t others = PLL_DIGRST | PLLA_HOLDPER | PLLA_HOLDCCP2 | PLLA_HOLDDSI0;
    static const struct pll plla = {
        "PLLA", CM_PLLA, A2W_PLLA_DIG0, A2W_PLLA_ANA0, A2W_PLLA_CTRL, A2W_PLLA_FRAC,
        XOSC_PLLA, LOCK_PLLA, PLLA_HOLDPER | PLLA_HOLDCORE | PLLA_HOLDCCP2 | PLLA_HOLDDSI0,
    };
    if (!pll_start(&plla))
        return false;
    set(A2W_PLLA_CORE, 4);
    set(CM_PLLA, others | PLLA_HOLDCORE | PLLA_LOADCORE);
    set(CM_PLLA, others | PLLA_HOLDCORE);
    return true;
}
