// SPDX-License-Identifier: GPL-2.0-only
/* Reading the SD card. */
#ifndef SD_H
#define SD_H

#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK    512u

/* False, after logging why, if there's no card or it doesn't start. */
bool sd_init(void);
bool sd_read(uint32_t block, uint32_t count, uint32_t *to);

#endif
