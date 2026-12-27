// SPDX-License-Identifier: GPL-2.0-only
/* The log, on the serial port: GPIO 14 (pin 8), 115200 baud, 8N1. fw_log (hw.h) writes to it;
 * it does %c %s %d %u %x, with a width and leading zeros. */
#ifndef UART_H
#define UART_H

#include <stdbool.h>
#include <stdint.h>

/* Works from the crystal, so nothing else needs to be set up, and later changes to the
 * core clock don't affect it. */
#define UART_HZ     19200000u
void uart_init(void);
/* Whether fw_log sends anything. It does to start with. */
void uart_log(bool on);

/* From now on fw_log also keeps what it says in RAM, just below the second stage, whether or not it's sent.
 * Linux can read it there, even if we've crashed: see tools/firmware-report.py. */
void keep_log(void);
#define LOG_SPACE   (32u << 10)
#define LOG_ADDRESS 0x1FFB8000u             /* RAM_SIZE - STAGE2_SPACE - LOG_SPACE */
#define LOG_MAGIC   0x474F4C46u
struct kept_log {
    uint32_t magic, written;                /* `written` goes on counting when it starts again at the top */
    char text[LOG_SPACE - 8];
};

#endif
