// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef TEMPERATURE_H
#define TEMPERATURE_H

#include <stdbool.h>
#include <stdint.h>

/* The chip's temperature, in thousandths of a degree C. Starts the sensor the first time. */
bool temperature(uint32_t *millidegrees);

#endif
