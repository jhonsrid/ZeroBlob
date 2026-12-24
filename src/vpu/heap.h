// SPDX-License-Identifier: GPL-2.0-only
/* Memory for src/third_party's malloc: a block of it, given out from the start. free does nothing;
 * instead, go back to an earlier mark. */
#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

void heap_init(void *start, uint32_t size);
uint32_t heap_mark(void);
void heap_release(uint32_t mark);

#endif
