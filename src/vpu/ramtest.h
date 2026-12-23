// SPDX-License-Identifier: GPL-2.0-only
/* RAM tests. They overwrite what they test, go round the caches, and log what they find. */
#ifndef RAMTEST_H
#define RAMTEST_H

#include <stdbool.h>
#include <stdint.h>

/* Each data and address line, using a few words from 1 MB up. */
bool ramtest_lines(void);
/* Every word from start to end (multiples of 32), flickering the LED. A different `seed` tests
 * different values. */
bool ramtest_range(uint32_t start, uint32_t end, uint32_t seed);

/* What went wrong first, for the LED:
 * 1  in the first 128 KB (which the L2 cache covered), and wrong again when read again
 * 2  there, but right when read again
 * 3  elsewhere, and wrong again
 * 4  elsewhere, but right when read again */
unsigned ramtest_kind(uint32_t address, bool wrong_again);
extern unsigned ramtest_first;

#endif
