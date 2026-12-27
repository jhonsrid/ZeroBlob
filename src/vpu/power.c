// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * From rpi-open-firmware (firmware/drivers/BCM2708PowerManagement.cc; Copyright (C) 2016-2017
 * Authors of rpi-open-firmware) and lk-overlay (platform/bcm28xx/power/power.c). The domains'
 * steps are also in Linux's bcm2835-power.c.
 */
#include "power.h"
#include "core.h"
#include "hw.h"

#define PASSWORD        0x5A000000u

#define   PM_UP             (1u << 0)
#define   PM_UP_OK          (1u << 1)
#define   PM_CONNECT_POWER  (1u << 2)
#define   PM_REPAIR_MEMORY  (1u << 3)
#define   PM_REPAIRED       (1u << 4)
#define   PM_CONNECT        (1u << 5)
#define   PM_ENABLE         (1u << 12)
#define   PM_CONFIG(n)      ((uint32_t)(n) << 16)

#define PM_USB          0x7E10005C
#define   USB_ON            (1u << 0)
#define PM_IMAGE        0x7E100108
#define   IMAGE_PERIPHERALS_RUN (1u << 6)
#define CM_PERIICTL     0x7E101020
#define   CM_GATE           (1u << 6)
#define CM_PERIIDIV     0x7E101024

static uint32_t value(uint32_t reg) { return reg_read(reg) & 0xFFFFFF; }
static void set(uint32_t reg, uint32_t v) { reg_write(reg, PASSWORD | v); }

/* Too much current at once and it never says it's OK, so start with a little: the configuration
 * bits set how much. */
static bool switch_on(uint32_t reg)
{
    for (uint32_t config = 0; config < 4; config++) {
        set(reg, (value(reg) & ~PM_CONFIG(3)) | PM_CONFIG(config) | PM_UP);
        if (reg_wait(reg, PM_UP_OK, PM_UP_OK, 10000))
            return true;
        fw_log("power: %08x isn't on yet (%08x)\n", (unsigned)reg, (unsigned)reg_read(reg));
    }
    return false;
}

unsigned power_domain_on(uint32_t reg, uint32_t running)
{
    unsigned problem = 0;
    set(reg, value(reg) & ~running);
    wait_us(15);
    if (!switch_on(reg)) {
        /* Off, and again with it enabled first. */
        set(reg, value(reg) & ~(PM_UP | PM_CONFIG(3)));
        wait_us(10000);
        set(reg, value(reg) | PM_ENABLE);
        if (!switch_on(reg))
            problem = 1;
    }
    set(reg, value(reg) | PM_CONNECT_POWER);
    set(reg, value(reg) | PM_REPAIR_MEMORY);
    if (!reg_wait(reg, PM_REPAIRED, PM_REPAIRED, 10000) && !problem)
        problem = 2;
    set(reg, value(reg) | PM_CONNECT);
    set(reg, value(reg) | PM_ENABLE);
    fw_log("power: %08x = %08x, problem %u\n", (unsigned)reg, (unsigned)reg_read(reg), problem);
    return problem;
}

static bool peripherals_ok;

unsigned peripherals_power_on(void)
{
    static bool done;
    static unsigned problem;
    if (done)
        return problem;
    done = true;
    problem = power_domain_on(PM_IMAGE, IMAGE_PERIPHERALS_RUN);
    peripherals_ok = !problem;
    set(PM_USB, USB_ON);
    wait_us(600);
    /* Its peripherals come out of reset with their clock stopped. */
    set(CM_PERIIDIV, 1u << 12);
    set(CM_PERIICTL, value(CM_PERIICTL) | CM_GATE);
    set(CM_PERIICTL, value(CM_PERIICTL) & ~CM_GATE);
    set(PM_IMAGE, value(PM_IMAGE) | IMAGE_PERIPHERALS_RUN);
    set(CM_PERIICTL, value(CM_PERIICTL) | CM_GATE);
    return problem;
}

bool peripherals_powered(void) { return peripherals_ok; }

#define PM_GRAFX        0x7E10010C
#define   V3D_RUN           (1u << 6)
#define CM_V3DCTL       0x7E101038
#define   CM_SRC_PLLC_CORE0 5u
#define   CM_ENABLE         (1u << 4)
#define   CM_BUSY           (1u << 7)
#define CM_V3DDIV       0x7E10103C
#define ASB_V3D_SLAVE   0x7E00A008          /* the bridges between its clock and the bus's */
#define ASB_V3D_MASTER  0x7E00A00C
#define   ASB_STOP          (1u << 0)
#define   ASB_STOPPED       (1u << 1)

static bool v3d_on;

#define V3D_MOST_HZ     300000000u          /* with Broadcom's firmware */
static uint32_t v3d_divider(void) { return (core_pll_hz + V3D_MOST_HZ - 1) / V3D_MOST_HZ; }
uint32_t v3d_hz(void) { return core_pll_hz / v3d_divider(); }

static bool v3d_clock(bool on)
{
    set(CM_V3DCTL, value(CM_V3DCTL) & ~CM_ENABLE);
    bool ok = reg_wait(CM_V3DCTL, CM_BUSY, 0, 1000);
    if (on) {
        set(CM_V3DCTL, CM_SRC_PLLC_CORE0);
        set(CM_V3DDIV, v3d_divider() << 12);
        set(CM_V3DCTL, CM_SRC_PLLC_CORE0 | CM_GATE);
        set(CM_V3DCTL, CM_SRC_PLLC_CORE0 | CM_GATE | CM_ENABLE);
        ok = reg_wait(CM_V3DCTL, CM_BUSY, CM_BUSY, 1000) && ok;
    }
    return ok;
}

static bool bridge(uint32_t reg, bool on)
{
    set(reg, on ? value(reg) & ~ASB_STOP : value(reg) | ASB_STOP);
    return reg_wait(reg, ASB_STOPPED, on ? 0 : ASB_STOPPED, 1000);
}

static bool v3d_start(void)
{
    static bool supplied;
    if (!supplied && power_domain_on(PM_GRAFX, V3D_RUN))
        return false;
    supplied = true;
    /* The reset needs some of its clock to get through, and then goes away with it stopped. */
    if (!v3d_clock(true))
        return false;
    wait_us(1);
    v3d_clock(false);
    set(PM_GRAFX, value(PM_GRAFX) | V3D_RUN);
    return v3d_clock(true) && bridge(ASB_V3D_MASTER, true) && bridge(ASB_V3D_SLAVE, true);
}

bool v3d_power(bool on)
{
    if (on == v3d_on)
        return true;
    fw_log("power: 3D %s\n", on ? "on" : "off");
    if (on) {
        v3d_on = v3d_start();
        if (!v3d_on)
            fw_log("power: 3D didn't start (power %08x, clock %08x)\n",
                   (unsigned)reg_read(PM_GRAFX), (unsigned)reg_read(CM_V3DCTL));
        return v3d_on;
    }
    /* If it won't let go of the bus, stopping it could hang that. */
    if (!bridge(ASB_V3D_SLAVE, false))
        return false;
    if (!bridge(ASB_V3D_MASTER, false)) {
        bridge(ASB_V3D_SLAVE, true);
        return false;
    }
    v3d_on = false;
    v3d_clock(false);
    set(PM_GRAFX, value(PM_GRAFX) & ~V3D_RUN);
    return true;
}

bool v3d_powered(void) { return v3d_on; }
