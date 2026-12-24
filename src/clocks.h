// SPDX-License-Identifier: GPL-2.0-only
/* The clocks and power that HDMI needs. */
#ifndef CLOCKS_H
#define CLOCKS_H

#include <stdbool.h>
#include <stdint.h>

/* The HDMI block's own power. Its registers can only be used with this and HSM on: without
 * them, reading one may hang the bus. */
void hdmi_power_on(void);
void hdmi_power_off(void);

/* HSM, the HDMI block's clock: 163.68 MHz, from PLLD (which must be running). It must be at
 * least 1% faster than the pixel clock. RPIZeroMonitor's sound works out its rate from this,
 * and expects PLLD (or the crystal) as the source. */
#define HSM_KHZ 163683u
#define HSM_HZ 163682864u       /* 500 MHz / 3.0547 */
bool hsm_on(void);
bool hsm_running(void);
bool hdmi_powered(void);
void hsm_off(void);

/* PLLH, which makes the pixel clock. False if it doesn't lock, or can't do the rate. */
bool pixel_clock_on(uint32_t hz);
#define PIXEL_MAX_HZ 162000000u /* 1% less than HSM */
void pixel_clock_off(void);

#endif
