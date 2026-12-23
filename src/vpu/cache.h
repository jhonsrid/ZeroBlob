// SPDX-License-Identifier: GPL-2.0-only
/* The GPU processor's caches: two L1 data caches, and the 128 KB L2 that the ARM shares. */
#ifndef CACHE_H
#define CACHE_H

#include <stdbool.h>

/* Write everything in them out to RAM, and empty them. Only for code that doesn't itself run
 * from the L2. False if it doesn't finish. */
bool cache_flush(void);

#endif
