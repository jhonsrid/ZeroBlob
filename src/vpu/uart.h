// SPDX-License-Identifier: GPL-2.0-only
/* The log, on the serial port: GPIO 14 (pin 8), 115200 baud, 8N1. fw_log (hw.h) writes to it;
 * it does %c %s %d %u %x, with a width and leading zeros. */
#ifndef UART_H
#define UART_H

#include <stdbool.h>

/* Works from the crystal, so nothing else needs to be set up, and later changes to the
 * core clock don't affect it. */
#define UART_HZ     19200000u
void uart_init(void);
/* Whether fw_log says anything. It does to start with. */
void uart_log(bool on);

#endif
