// SPDX-License-Identifier: GPL-2.0-or-later
/* The parts of the chip that are off until they're wanted. */
#ifndef POWER_H
#define POWER_H

#include <stdbool.h>
#include <stdint.h>

/* Turn on the domain with this control register, holding it in reset (the bits `running`, which
 * are left clear). Returns what it never acknowledged: 0 nothing, 1 the power, 2 its memory. It
 * carries on regardless: whether what's in it works is what matters. */
unsigned power_domain_on(uint32_t reg, uint32_t running);

/* The "image" domain's peripherals, and the USB controller, which is one. HDMI and the pixel
 * valves need this too: using their registers without it is a bus error. The OS looks at USB's
 * before asking for power. Returns as power_domain_on does. */
unsigned peripherals_power_on(void);
bool peripherals_powered(void);

#endif
