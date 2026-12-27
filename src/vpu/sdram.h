// SPDX-License-Identifier: GPL-2.0-or-later
/* The RAM: a 512 MB LPDDR2 chip, on top of the processor. */
#ifndef SDRAM_H
#define SDRAM_H

#include <stdbool.h>
#include <stdint.h>

/* The GPU's view of RAM that bypasses its caches. */
#define RAM_UNCACHED    0xC0000000u
#define RAM_SIZE        (512u << 20)
/* The second stage, with its data and stack: the end of the RAM. The same is in stage2.ld. */
#define STAGE2_SPACE    (256u << 10)
#define STAGE2_ADDRESS  (RAM_UNCACHED | (RAM_SIZE - STAGE2_SPACE))

/* Where trial.h's other second stage goes: under that and the log (uart.h). The same is in the Makefile. */
#define TRIAL_ADDRESS   0xDFF80000u
#define TRIAL_SPACE     (224u << 10)

enum sdram_result { SDRAM_OK, SDRAM_NO_RESPONSE, SDRAM_UNKNOWN_CHIP };

#define SDRAM_HZ        398400000u
/* Start it, at 398 MHz. Must run from the L2 cache. */
enum sdram_result sdram_init(void);

#endif
