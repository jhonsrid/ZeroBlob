// SPDX-License-Identifier: GPL-2.0-only
/*
 * The second stage, at the top of the RAM: loads kernel.img, starts the ARM, and then stays to
 * answer its requests. Three quick flashes of the LED say it's running; after that the LED is
 * the OS's, unless something fails.
 */
#include "arm.h"
#include "boot.h"
#include "cache.h"
#include "chip.h"
#include "config.h"
#include "core.h"
#include "display.h"
#include "edid.h"
#include "fat.h"
#include "gpio.h"
#include "hw.h"
#include "led.h"
#include "mailbox.h"
#include "power.h"
#include "ramtest.h"
#include "runtime.h"
#include "scaler.h"
#include "screen.h"
#include "tree.h"
#include "trial.h"
#include "usb_phy.h"
#include "sd.h"
#include "sdram.h"
#include "speed.h"
#include "uart.h"

#define MB          (1u << 20)
#define PM_RSTS     0x7E100020
#define DMA_ENABLE  0x7E007FF0
_Static_assert(LOG_ADDRESS == RAM_SIZE - STAGE2_SPACE - LOG_SPACE, "the log is in the wrong place");

/* The partition that a reboot asked for is in every other bit of the reset status. */
static uint32_t wanted_partition(void)
{
    uint32_t rsts = reg_read(PM_RSTS), partition = 0;
    for (uint32_t i = 0; i < 6; i++)
        partition |= (rsts >> i * 2 & 1) << i;
    return partition;
}

static const char *screen_name(void)
{
    static uint8_t edid[2 * EDID_BLOCK];
    static char name[EDID_NAME];
    if (!name[0] && !peripherals_power_on())
        edid_name(edid, edid_read(edid), name);
    return name;
}

static void configure(void)
{
    const struct config_board board = {
        .serial = chip_serial(), .type = chip_revision() >> 4 & 0xFF,
        .partition = wanted_partition(), .boot_partition = fat_partition(),
        .customer_otp = chip_customer_otp, .pin = gpio_level, .screen_name = screen_name,
        .file = boot_text_file,
    };
    boot_configure(&board);
    if (!boot_has_config())
        return;
    const char *pins;
    for (uint32_t at = 0; (pins = config_each("gpio", &at)); )
        if (!gpio_option(pins))
            fw_log("config: gpio=%s makes no sense\n", pins);
    uart_log(config_number("uart_2ndstage", 0));
    display_configure();
    int32_t ms = (config_number("bootcode_delay", 0) + config_number("boot_delay", 0)) * 1000 +
                 config_number("boot_delay_ms", 0);
    for (; ms > 0; ms--)
        wait_us(1000);
}

/* Our own serial output is over: leave the pins as the OS expects. */
static void hand_over_uart(void)
{
    if (!boot_has_config())
        return;
    bool on = config_number("enable_uart", 1);
    gpio_function(14, on ? GPIO_ALT0 : GPIO_INPUT);
    gpio_function(15, on ? GPIO_ALT0 : GPIO_INPUT);
    if (!on)
        uart_log(false);
}

/* What Linux needs, besides what RPIZeroMonitor does: Broadcom's firmware leaves these on. */
static void prepare_for_linux(void)
{
    struct surface s;
    bool splash = !config_number("disable_splash", 0);
    if (screen_for_linux(splash, config_number("framebuffer_depth", 32) == 16 ? 16 : 32, &s) &&
        tree_screen(boot.tree, s.address & (RAM_SIZE - 1), s.width, s.height, s.pitch, s.depth))
        fw_log("Linux has a framebuffer from the start, %ux%u, %u bits\n", (unsigned)s.width,
               (unsigned)s.height, (unsigned)s.depth);
    if (!spare_pll_on())
        fw_log("Linux will have to do without PLLA\n");
    reg_write(DMA_ENABLE, 0x7FFF);
}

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
    keep_log();
    fw_log("Second stage\n");
    if (trial_begin())
        boot_config_name = "trial.txt";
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
    trial_other_stage();
    configure();
    uint32_t start = now_us();
    if (!boot_load())
        fail(FAIL_KERNEL);
    fw_log("Loaded everything in %u ms\n", (unsigned)((now_us() - start) / 1000));
    if (!cache_flush())
        fail(FAIL_CACHE);
    if (!same_through_cache(boot.kernel, boot.kernel + boot.kernel_size))
        fail_at(FAIL_RAM_TEST, 4, ramtest_first);

    speed_init();
    /* The LED is off for this and on for the screen: if either hangs, it stays like that. */
    progress = 6;
    unsigned power = peripherals_power_on();
    if (power)
        fail_at(FAIL_SCREEN, SCREEN_NO_POWER, power);
    led(true);
    enum screen_problem screen = screen_on(!config_number("disable_splash", 0));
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
    if (boot.tree) {
        prepare_for_linux();
        /* Only now is it finished. */
        if (!same_through_cache(boot.tree, boot.tree + boot.tree_size))
            fail_at(FAIL_RAM_TEST, 4, ramtest_first);
    }
    hand_over_uart();
    config_log_unused();
    enum arm_result arm = arm_start();
    if (arm != ARM_OK)
        fail_at(FAIL_ARM, arm, arm_power_problem);
    speed_start();
    if (boot.tree) {
        /* The serial port is Linux's now. It takes its time, and if it stops before it asks for
         * anything, this LED may be all there is to say so: on and off, twice a second. */
        uart_log(false);
        for (bool on = true; !mailbox_serve(250000); on = !on) {
            led(on);
            speed_check();
            trial_check();
        }
        led(false);
    } else if (!mailbox_serve(5000000)) {
        fw_log("The ARM hasn't asked for anything\n");
        fail_at(FAIL_ARM, led_is_on() ? ARM_NO_REQUEST : ARM_NO_KERNEL, arm_power_problem);
    }
    progress = 8;
    for (;;) {
        mailbox_serve(1000000);
        speed_check();
        trial_check();
    }
}
