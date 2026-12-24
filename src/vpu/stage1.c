// SPDX-License-Identifier: GPL-2.0-only
/*
 * The first stage, running from the L2 cache: starts the core clock and the RAM, then copies
 * the second stage to the top of the RAM and goes there. The LED is on until then.
 */
#include "core.h"
#include "hw.h"
#include "led.h"
#include "ramtest.h"
#include "runtime.h"
#include "sdram.h"
#include "uart.h"

#define PM_RSTS     0x7E100020

#define   PARTITION         0x555u          /* every other bit; 63 is "stay off" */
#define GPLEV0      0x7E200034

/* Linux turns the Pi off by restarting it with that. Nothing is running yet but this and a little of
 * the chip. As with Broadcom's firmware, connecting GPIO 3 to ground starts it again. */
static void stay_off(void)
{
    uint32_t status = reg_read(PM_RSTS) & 0xFFFFFF;
    if ((status & PARTITION) != PARTITION)
        return;
    fw_log("Off, until GPIO 3 is low\n");
    led(false);
    while (reg_read(GPLEV0) & 1u << 3)
        wait_us(10000);
    reg_write(PM_RSTS, 0x5A000000 | (status & ~PARTITION));
    led(true);
}

static void next(void)
{
    extern const uint32_t stage2_start[], stage2_end[];         /* stage2_image.S */
    volatile uint32_t *to = (volatile uint32_t *)STAGE2_ADDRESS;
    unsigned words = (unsigned)(stage2_end - stage2_start);
    fw_log("Going to the second stage, %u bytes at %08x\n", words * 4, (unsigned)STAGE2_ADDRESS);
    for (unsigned i = 0; i < words; i++)
        to[i] = stage2_start[i];
    for (unsigned i = 0; i < words; i++)
        if (to[i] != stage2_start[i])
            fail_at(FAIL_RAM_TEST, 2, to[i] == stage2_start[i] ? 4 : 3);
    ((void (*)(void))(STAGE2_ADDRESS + 0x200))();
}

void stage_main(uint32_t version)
{
    led_init();
    led(true);
    timer_init();
    uart_init();
    fw_log("\n\nRPIZeroFirmware: processor %08x, reset status %08x\n", (unsigned)version,
           (unsigned)reg_read(PM_RSTS));
    stay_off();
    if (!core_fast())
        fail(FAIL_CLOCK);
    enum sdram_result r = sdram_init();
    if (r != SDRAM_OK)
        fail(r == SDRAM_UNKNOWN_CHIP ? FAIL_RAM_UNKNOWN : FAIL_RAM_START);
    if (!ramtest_lines())
        fail_at(FAIL_RAM_TEST, 1, ramtest_first);
    next();
    fail(FAIL_EXCEPTION);
}
