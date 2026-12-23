// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Starting the RAM. The sequence and values are from rpi-open-firmware (firmware/sdram.c), by
 * way of lk-overlay (platform/bcm28xx/rpi-ddr2/sdram.c):
 *   Copyright (C) 2016-2017 Authors of rpi-open-firmware
 *   Copyright (C) 2016 Julian Brown
 * Here, everything that waits gives up in the end, and it's only for the Zero's 512 MB chip.
 *
 * There's no documentation. The controller (SD_) talks to the chip through two "PHYs", for
 * addresses (APHY_) and data (DPHY_). First it runs slowly, from the crystal, to calibrate
 * them and ask the chip what it is; then from the address PHY's own PLL, at full speed.
 */
#include "sdram.h"
#include "hw.h"

#define PASSWORD                0x5A000000u
#define PM_SMPS                 0x7E10006C
#define A2W_SMPS_LDO0           0x7E1020D0
#define A2W_SMPS_LDO1           0x7E1020D4
#define A2W_XOSC_CTRL           0x7E102190
#define   XOSC_DDR                  (1u << 4)

#define CM_SDCCTL               0x7E1011A8
#define   SDCCTL_SRC                0xFu
#define   SDCCTL_SRC_CRYSTAL        1u
#define   SDCCTL_ENABLE             (1u << 4)
#define   SDCCTL_BUSY               (1u << 7)
#define   SDCCTL_CTRL               (0xFu << 12)
#define   SDCCTL_CTRL_PHY_PLL       (4u << 12)
#define   SDCCTL_ACCEPTED           (1u << 16)
#define   SDCCTL_UPDATE             (1u << 17)
#define CM_SDCDIV               0x7E1011AC

#define SD_CS                   0x7EE00000
#define   CS_RESTART                (1u << 0)
#define   CS_ENABLE                 (1u << 1)
#define   CS_POWER_DOWN             (1u << 2)
#define   CS_STANDBY                (1u << 3)
#define   CS_STATS                  (1u << 6)
#define   CS_UP                     (1u << 15)
#define   CS_KEEP_DELAYS            (1u << 18)
#define   CS_SHUTDOWN_TIME(n)       ((uint32_t)(n) << 19)
#define SD_SA                   0x7EE00004
#define SD_SB                   0x7EE00008
#define SD_SC                   0x7EE0000C
#define SD_PT2                  0x7EE00010
#define SD_PT1                  0x7EE00014
#define SD_PHYC                 0x7EE00060
#define SD_MRT                  0x7EE00064
#define SD_MR                   0x7EE00090
#define   MR_WRITE                  (1u << 28)
#define   MR_HI_Z                   (1u << 29)
#define   MR_TIMED_OUT              (1u << 30)
#define   MR_DONE                   (1u << 31)
#define SD_SD                   0x7EE00094
#define SD_SE                   0x7EE00098

#define APHY_DLL_RESET          0x7EE06004
#define APHY_DLL_LOCK           0x7EE06020
#define APHY_PLL_RESET          0x7EE06024      /* 0 resets */
#define APHY_PLL_DIVIDER_RESET  0x7EE06028      /* 0 resets */
#define APHY_PLL_FREQUENCY0     0x7EE0602C
#define APHY_PLL_FREQUENCY1     0x7EE06030
#define APHY_PLL_MDIV           0x7EE06034
#define APHY_PLL_LOCK           0x7EE06048
#define APHY_PLL_POWER_DOWN     0x7EE06058
#define APHY_PAD_DRIVE          0x7EE06068
#define APHY_PVT_CONTROL        0x7EE06070
#define APHY_PVT_STATUS         0x7EE06078
#define APHY_BIST_CONTROL       0x7EE06080
#define DPHY_DLL_RESET          0x7EE07004
#define DPHY_DLL_LOCK           0x7EE07018
#define DPHY_READ_GATE          0x7EE07040
#define DPHY_PHY_MISC           0x7EE07048
#define DPHY_PAD_DRIVE          0x7EE0704C
#define DPHY_PAD_MISC           0x7EE07050
#define DPHY_PVT_CONTROL        0x7EE07054
#define DPHY_PVT_STATUS         0x7EE0705C

/* The chip's own "mode registers" (from the LPDDR2 standard). */
#define MODE_LATENCY            2
#define MODE_DRIVE_STRENGTH     3
#define MODE_MANUFACTURER       5
#define MODE_TYPE_AND_SIZE      8
#define   TYPE_512MB                0x18
#define MODE_CALIBRATE          10

#define PLL_MULTIPLIER          83u             /* 19.2 MHz * 83 / 4 = 398.4 MHz */

static bool ok;                                 /* nothing has timed out so far */

static void wait_for(const char *what, uint32_t reg, uint32_t mask, uint32_t want)
{
    if (!ok)
        return;                                 /* one failure is enough to wait for */
    if (!reg_wait(reg, mask, want, 100000)) {
        fw_log("sdram: timed out: %s (%08x = %08x)\n", what, (unsigned)reg,
               (unsigned)reg_read(reg));
        ok = false;
    }
}

/* --- its clock --- */

static uint32_t clock_control(void) { return reg_read(CM_SDCCTL) & 0xFFFFFF; }

/* Change bits of the clock's control register with the controller's agreement. */
static void clock_update(uint32_t clear, uint32_t set)
{
    reg_write(CM_SDCCTL, PASSWORD | clock_control() | SDCCTL_UPDATE);
    wait_for("clock update", CM_SDCCTL, SDCCTL_ACCEPTED, SDCCTL_ACCEPTED);
    reg_write(CM_SDCCTL, PASSWORD | (clock_control() & ~clear) | set);
    reg_write(CM_SDCCTL, PASSWORD | (clock_control() & ~SDCCTL_UPDATE));
    wait_for("clock update's end", CM_SDCCTL, SDCCTL_ACCEPTED, 0);
}

static void clock_from_crystal(void)
{
    reg_write(CM_SDCDIV, PASSWORD | 1u << 12);
    reg_write(CM_SDCCTL, PASSWORD | (clock_control() & ~SDCCTL_SRC) | SDCCTL_SRC_CRYSTAL);
    reg_write(CM_SDCCTL, PASSWORD | clock_control() | SDCCTL_ENABLE);
    wait_for("clock", CM_SDCCTL, SDCCTL_BUSY, SDCCTL_BUSY);
    clock_update(SDCCTL_CTRL, 0);
}

/* --- the PHYs --- */

static void reset_dlls(void)
{
    reg_write(APHY_BIST_CONTROL, 0x30);         /* the controller is to leave them alone */
    reg_write(DPHY_DLL_RESET, 1);
    reg_write(APHY_DLL_RESET, 1);
    for (int i = 0; i < 4; i++)
        reg_read(SD_CS);                        /* a short delay */
    reg_write(DPHY_DLL_RESET, 0);
    reg_write(APHY_DLL_RESET, 0);
    wait_for("data DLL lock", DPHY_DLL_LOCK, 0xFFFF, 0xFFFF);
}

static void reset_phys(void)
{
    reg_write(SD_PHYC, 1);
    wait_us(64);
    reg_write(SD_PHYC, 0);
    reg_write(DPHY_PHY_MISC, 7);
    reg_write(DPHY_PAD_MISC, 0);
    reg_write(DPHY_READ_GATE, 0x11);
    reset_dlls();
    reg_write(APHY_BIST_CONTROL, 0);
}

/* --- the chip's mode registers --- */

static void mode_wait(void) { wait_for("mode register", SD_MR, MR_DONE, MR_DONE); }

static void mode_write(uint32_t number, uint32_t value)
{
    mode_wait();
    reg_write(SD_MR, number | value << 8 | MR_WRITE);
}

static void mode_write_wait(uint32_t number, uint32_t value)
{
    mode_write(number, value);
    mode_wait();
    if (ok && reg_read(SD_MR) & MR_TIMED_OUT) {
        fw_log("sdram: the chip didn't take mode register %u\n", (unsigned)number);
        ok = false;
    }
}

static uint32_t mode_read(uint32_t number)
{
    mode_wait();
    reg_write(SD_MR, number);
    mode_wait();
    uint32_t v = reg_read(SD_MR);
    if (ok && v & MR_TIMED_OUT) {
        fw_log("sdram: the chip didn't answer for mode register %u\n", (unsigned)number);
        ok = false;
    }
    return v >> 16 & 0xFF;
}

/* --- the two steps --- */

static void calibrate(void)
{
    /* Some revisions of the processor need a different drive strength. */
    uint32_t cpu;
    __asm__("version %0" : "=r"(cpu));
    bool other = (cpu >> 4 & 0xFFF) == 0x14;
    uint32_t drive = other ? 2 : 3;
    fw_log("sdram: processor version %08x, data drive %u\n", (unsigned)cpu, (unsigned)drive);

    mode_write_wait(0xFF, 0);
    mode_write_wait(MODE_LATENCY, 4);           /* read 6, write 3 */
    reg_write(APHY_PAD_DRIVE, 0x333);
    reg_write(DPHY_PAD_DRIVE, drive << 8 | drive << 4 | 3);

    /* The PHYs' calibration for process, voltage and temperature. */
    reg_write(APHY_BIST_CONTROL, 0x20);
    reg_write(APHY_PVT_CONTROL, 1);
    wait_for("address calibration", APHY_PVT_STATUS, 2, 2);
    reg_write(DPHY_PVT_CONTROL, 1);
    wait_for("data calibration", DPHY_PVT_STATUS, 2, 2);
    reg_write(APHY_BIST_CONTROL, 0);

    /* The chip's. */
    uint32_t mrt = reg_read(SD_MRT);
    reg_write(SD_MRT, 20);
    reg_write(SD_MR, MODE_CALIBRATE | 0xFF << 8 | MR_WRITE | MR_HI_Z);
    mode_wait();
    reg_write(SD_MRT, mrt);
    mode_write(MODE_DRIVE_STRENGTH, other ? 3 : 2);
}

static void full_speed(void)
{
    reg_write(SD_CS, (reg_read(SD_CS) & ~(CS_KEEP_DELAYS | CS_POWER_DOWN | CS_RESTART)) |
                     CS_STANDBY);
    wait_for("controller stopping", SD_CS, CS_UP, 0);
    clock_update(SDCCTL_ENABLE | SDCCTL_CTRL, 0);

    reg_write(APHY_PLL_POWER_DOWN, 0);
    reg_write(APHY_PLL_RESET, 0);
    reg_write(APHY_PLL_DIVIDER_RESET, 0);
    reg_write(APHY_PLL_FREQUENCY0, 1u << 16 | PLL_MULTIPLIER);
    reg_write(APHY_PLL_FREQUENCY1, 0);
    reg_write(APHY_PLL_MDIV, 0);
    reg_write(APHY_PLL_RESET, 1);
    wait_for("PLL lock", APHY_PLL_LOCK, 1u << 16, 1u << 16);
    reg_write(APHY_PLL_DIVIDER_RESET, 1);
    clock_update(SDCCTL_CTRL, SDCCTL_CTRL_PHY_PLL);

    /* Timings, in 2.5 ns clocks. */
    reg_write(SD_SA, 3113u << 16 |              /* refresh every 7.8 us */
                     1u << 8 | 1u << 7 | 1u | 0x3214);
    reg_write(SD_SB, 1u << 7 | 1u << 4 |        /* may reorder; 8 banks */
                     2u << 5 | 2u << 2 | 2u);   /* the 512 MB chip's banks, rows and columns */
    reg_write(SD_SC, 50u << 24 | 2u << 20 | 7u << 8 | 4u << 4 | 3u);    /* RFC RRD WR WTR WL */
    reg_write(SD_SD, 7u << 28 | 24u << 20 | 1u << 16 | 15u << 8 | 6u << 4 | 6u);
                                                /* RPab RC XP RAS RPpb RCD */
    reg_write(SD_SE, 1u << 28 | 4u << 20 | 18u << 12 | 1u << 8 | 54u);  /* RL FAW RTP XSR */
    reg_write(SD_PT1, 79800u << 8 | 40u);
    reg_write(SD_PT2, 3990);
    reg_write(SD_MRT, 3);

    reset_dlls();
    wait_for("address DLL lock", APHY_DLL_LOCK, ~0u, 3);
    reg_write(APHY_BIST_CONTROL, 0);
    reg_write(SD_CS, CS_SHUTDOWN_TIME(4) | CS_STATS | CS_ENABLE | CS_RESTART);
    if (!reg_wait(SD_CS, CS_UP, CS_UP, 100000))     /* nobody else checks this, so carry on */
        fw_log("sdram: the controller doesn't say it's up (%08x)\n", (unsigned)reg_read(SD_CS));
}

enum sdram_result sdram_init(void)
{
    ok = true;
    reg_write(PM_SMPS, PASSWORD | 1);
    reg_write(A2W_SMPS_LDO1, PASSWORD | 0x40000);
    reg_write(A2W_SMPS_LDO0, PASSWORD);
    reg_write(A2W_XOSC_CTRL, PASSWORD | (reg_read(A2W_XOSC_CTRL) & 0xFFFFFF) | XOSC_DDR);

    clock_from_crystal();
    reset_phys();
    if (!ok)
        return SDRAM_NO_RESPONSE;

    reg_write(SD_SA, 0x006E3395);               /* slow, safe timings */
    reg_write(SD_SB, 0x000000F9);
    reg_write(SD_SC, 0x06000431);
    reg_write(SD_SD, 0x10000011);
    reg_write(SD_SE, 0x10106000);
    reg_write(SD_PT1, 0x000AF002);
    reg_write(SD_PT2, 0x0000008C);
    reg_write(SD_MRT, 0x00000003);
    reg_write(SD_CS, 0x00200042);
    wait_for("controller starting", SD_CS, CS_UP, CS_UP);
    mode_write(MODE_LATENCY, 4);
    calibrate();

    uint32_t maker = mode_read(MODE_MANUFACTURER), type = mode_read(MODE_TYPE_AND_SIZE);
    if (!ok)
        return SDRAM_NO_RESPONSE;
    fw_log("sdram: maker %u (1 Samsung, 3 Elpida, 6 Hynix), type %02x (18 is 512 MB)\n",
           (unsigned)maker, (unsigned)type);
    if (type != TYPE_512MB)
        return SDRAM_UNKNOWN_CHIP;

    full_speed();
    return ok ? SDRAM_OK : SDRAM_NO_RESPONSE;
}
