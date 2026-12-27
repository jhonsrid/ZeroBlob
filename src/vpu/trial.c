// SPDX-License-Identifier: GPL-2.0-only
#include "trial.h"
#include "config.h"
#include "fat.h"
#include "hw.h"
#include "sdram.h"

#define PASSWORD    0x5A000000u
#define PM_RSTC     0x7E10001C
#define   RSTC_ACTION       (3u << 4)
#define   RSTC_RESET        (2u << 4)
#define PM_RSTS     0x7E100020
#define   PARTITION         0x555u          /* every other bit */
#define   ASKED             0x554u          /* 62 */
#define   GOING             0x551u          /* 61: trial.bin is about to run */
#define PM_WDOG     0x7E100024
#define   LONGEST           0xFFFFFu        /* 16 seconds */

static bool trying, other_stage;

static void set_partition(uint32_t bits)
{
    reg_write(PM_RSTS, PASSWORD | (reg_read(PM_RSTS) & 0xFFFFFF & ~PARTITION) | bits);
}

static void start_watchdog(void)
{
    reg_write(PM_WDOG, PASSWORD | LONGEST);
    reg_write(PM_RSTC, PASSWORD | (reg_read(PM_RSTC) & 0xFFFFFF & ~RSTC_ACTION) | RSTC_RESET);
}

bool trial_begin(void)
{
    uint32_t asked = reg_read(PM_RSTS) & PARTITION;
    trying = asked == ASKED || asked == GOING;
    other_stage = asked == ASKED;
    if (trying) {
        set_partition(0);                   /* only once, whatever happens */
        start_watchdog();
        fw_log("This is a trial\n");
    }
    return trying;
}

void trial_other_stage(void)
{
    if (!other_stage || !fat_load("trial.bin", (uint32_t *)TRIAL_ADDRESS, TRIAL_SPACE))
        return;
    fw_log("Going to trial.bin\n");
    set_partition(GOING);
    start_watchdog();
    ((void (*)(void))(TRIAL_ADDRESS + 0x200))();
}

void trial_check(void)
{
    if (trying && now_us() / 1000000 < (uint32_t)config_number("trial_seconds", 60))
        start_watchdog();
}
