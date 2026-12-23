// SPDX-License-Identifier: GPL-2.0-only
/* Slowing the ARM down when the chip is too hot. */
#ifndef COOLING_H
#define COOLING_H

#include <stdint.h>

#define COOLING_HOT     80000u      /* thousandths of a degree C: half speed from here, */
#define COOLING_COOL    75000u      /* until it's back to this */

/* Call this often, once the ARM is running. It looks at the temperature once a second. */
void cooling_check(void);

/* In the bits that the mailbox's "throttled" tag uses: is it slowed now, and has it ever been? */
uint32_t cooling_flags(void);

#endif
