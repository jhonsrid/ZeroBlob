// SPDX-License-Identifier: GPL-2.0-only
#include "led.h"
#include "hw.h"
#include "runtime.h"

/* GPIO 47 on the Zero; low is on. */
#define GPFSEL4     0x7E200010
#define GPSET1      0x7E200020
#define GPCLR1      0x7E20002C
#define GPLEV1      0x7E200038
#define PIN         (1u << (47 - 32))

void led_init(void)
{
    led(false);
    reg_write(GPFSEL4, (reg_read(GPFSEL4) & ~(7u << 21)) | 1u << 21);     /* an output */
}

void led(bool on) { reg_write(on ? GPCLR1 : GPSET1, PIN); }

bool led_is_on(void) { return !(reg_read(GPLEV1) & PIN); }

void led_blink(unsigned count)
{
    while (count--) {
        led(true);
        wait_us(200000);
        led(false);
        wait_us(300000);
    }
}

static void long_flashes(unsigned count)
{
    if (count)
        wait_us(2500000);                   /* clearly longer than between flashes */
    while (count--) {
        led(true);
        wait_us(700000);
        led(false);
        wait_us(400000);
    }
}

void fail_at(enum failure why, unsigned where, unsigned what)
{
    fw_log("\nStopped: failure %d, %u, %u\n", (int)why, where, what);
    for (;;) {
        wait_us(6000000);
        led_blink(why);
        long_flashes(where);
        long_flashes(what);
        if (why == FAIL_EXCEPTION)
            long_flashes(progress);
    }
}

void fail(enum failure why) { fail_at(why, 0, 0); }
