// SPDX-License-Identifier: GPL-2.0-only
/* The GPU processor's own clocks, and those that come from the same PLL. */
#ifndef CORE_H
#define CORE_H

#include <stdbool.h>
#include <stdint.h>

/* Make the system timer count microseconds. Everything that waits needs this first. */
void timer_init(void);
/* From the 19.2 MHz crystal, which we start on, to 250 MHz. False if the PLL doesn't lock. */
#define CORE_START_HZ   250000000u
bool core_fast(void);
/* Then to anything up to CORE_MOST_HZ, which needs more voltage: see speed.h. The SD card's clock and
 * I2C's come from this, so nothing may be using them. False if it stays as it was. */
#define CORE_MOST_HZ    400000000u
bool core_speed(uint32_t hz);
extern uint32_t core_hz;        /* what it is now */
extern uint32_t core_pll_hz;    /* and what PLLC gives it, and the 3D core, to divide */
/* PLLD, with its "peripheral" output at 500 MHz: HDMI's clock is made from that. */
bool peripheral_pll_on(void);
/* PLLA, which nothing here uses. But Linux turns on every PLL that the chip has, and waits for it. */
bool spare_pll_on(void);
/* The clock for the OS's SD controller. */
#define EMMC_HZ     100000000u
bool emmc_clock_on(void);       /* after peripheral_pll_on, which it runs from */

#endif
