// SPDX-License-Identifier: GPL-2.0-only
/* How fast the ARM and the core run, and the voltage that they need: what config.txt allows, what the
 * OS asks for, and slowing down when the chip is hot. */
#ifndef SPEED_H
#define SPEED_H

#include <stdbool.h>
#include <stdint.h>

/* Read config.txt's options, and change the core's clock if it says to. Call this after the last use of
 * the SD card, whose clock comes from the core's, and before anything else that does is set up. */
void speed_init(void);
/* The ARM is running: full speed for the first minute (initial_turbo), or until the OS asks. */
void speed_start(void);
/* Call this often from then on. It looks at the temperature once a second. */
void speed_check(void);

/* The OS wants the ARM at this speed. It gets the nearest that's allowed. */
void speed_request(uint32_t hz);
uint32_t speed_least(void);
uint32_t speed_most(void);
bool speed_is_turbo(void);              /* faster than the least */

/* The core's voltage, in microvolts, as Broadcom's firmware would report it. */
uint32_t voltage_now(void);
uint32_t voltage_least(void);
uint32_t voltage_most(void);

/* Thousandths of a degree C, where it slows down most. */
uint32_t speed_hot(void);
/* In the bits that the mailbox's "throttled" tag uses: is it slowed now, and has it ever been? */
uint32_t speed_flags(void);

#endif
