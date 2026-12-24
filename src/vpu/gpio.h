// SPDX-License-Identifier: GPL-2.0-only
/* The pins. */
#ifndef GPIO_H
#define GPIO_H

#include <stdbool.h>
#include <stdint.h>

#define GPIO_PINS   54u

enum gpio_function { GPIO_INPUT, GPIO_OUTPUT, GPIO_ALT5, GPIO_ALT4, GPIO_ALT0, GPIO_ALT1, GPIO_ALT2,
                     GPIO_ALT3 };
void gpio_function(uint32_t pin, enum gpio_function f);
bool gpio_level(uint32_t pin);
/* What config.txt's "gpio" says, such as "17-21,4=op,dh". False if part of it makes no sense; then
 * nothing changes. */
bool gpio_option(const char *text);

#endif
