// SPDX-License-Identifier: GPL-2.0-only
/*
 * The second stage, at the top of the RAM: loads kernel.img, starts the ARM, and then stays to
 * answer its requests. Three quick flashes of the LED say it's running; after that the LED is
 * the OS's, unless something fails.
 */
#include "arm.h"
#include "cache.h"
#include "cooling.h"
#include "core.h"
#include "fat.h"
#include "hw.h"
#include "led.h"
#include "mailbox.h"
#include "power.h"
#include "ramtest.h"
#include "runtime.h"
#include "screen.h"
#include "usb_phy.h"
#include "sd.h"
#include "sdram.h"

#define MB          (1u << 20)

/* Does the ARM's view of the kernel, through the cache, match what was loaded? */
static bool same_through_cache(uint32_t start, uint32_t end)
{
    for (uint32_t a = start; a < end; a += 4) {
        uint32_t cached = *(volatile uint32_t *)(ARM_RAM | a);
        uint32_t direct = *(volatile uint32_t *)(RAM_UNCACHED | a);
        if (cached != direct) {
            fw_log("%08x: %08x in the cache, %08x in RAM\n", (unsigned)a, (unsigned)cached,
                   (unsigned)direct);
            ramtest_first = ramtest_kind(a, *(volatile uint32_t *)(ARM_RAM | a) !=
                                                *(volatile uint32_t *)(RAM_UNCACHED | a));
            return false;
        }
    }
    return true;
}

void stage_main(uint32_t version)
{
    (void)version;
    fw_log("Second stage\n");
    led(false);
    wait_us(300000);
    for (int i = 0; i < 3; i++) {
        led(true);
        wait_us(60000);
        led(false);
        wait_us(120000);
    }

    /* The first stage is still in the caches, waiting to be written to the start of the RAM. */
    if (!cache_flush())
        fail(FAIL_CACHE);
    if (!ramtest_range(0, MB, 0) || !ramtest_range(0, MB, ~0u))
        fail_at(FAIL_RAM_TEST, 3, ramtest_first);

    if (!sd_init() || !fat_init())
        fail(FAIL_CARD);
    uint32_t start = now_us();
    uint32_t size = fat_load("KERNEL  IMG", (uint32_t *)(RAM_UNCACHED | KERNEL_ADDRESS), 16 * MB);
    if (!size)
        fail(FAIL_KERNEL);
    fw_log("Loaded kernel.img, %u bytes, in %u ms\n", (unsigned)size,
           (unsigned)((now_us() - start) / 1000));
    if (!cache_flush())
        fail(FAIL_CACHE);
    if (!same_through_cache(KERNEL_ADDRESS, KERNEL_ADDRESS + size))
        fail_at(FAIL_RAM_TEST, 4, ramtest_first);

    /* The LED is off for this and on for the screen: if either hangs, it stays like that. */
    progress = 6;
    unsigned power = peripherals_power_on();
    if (power)
        fail_at(FAIL_SCREEN, SCREEN_NO_POWER, power);
    led(true);
    enum screen_problem screen = screen_on();
    led(false);
    if (screen)
        fail_at(FAIL_SCREEN, screen, 0);
    progress = 9;
    if (!usb_phy_on())                  /* the OS is still some use without USB */
        for (int i = 0; i < 3; i++) {
            led(true);
            wait_us(2000000);
            led(false);
            wait_us(1000000);
        }
    progress = 7;

    emmc_clock_on();                    /* the OS's SD controller */
    enum arm_result arm = arm_start();
    if (arm != ARM_OK)
        fail_at(FAIL_ARM, arm, arm_power_problem);
    if (!mailbox_serve(5000000)) {
        fw_log("The ARM hasn't asked for anything\n");
        fail_at(FAIL_ARM, led_is_on() ? ARM_NO_REQUEST : ARM_NO_KERNEL, arm_power_problem);
    }
    progress = 8;
    for (;;) {
        mailbox_serve(1000000);
        cooling_check();
    }
}
