// SPDX-License-Identifier: GPL-2.0-only
/* Loading files from the card's first FAT16 or FAT32 partition. */
#ifndef FAT_H
#define FAT_H

#include <stdbool.h>
#include <stdint.h>

/* Find the partition. */
bool fat_init(void);
/* Load a file from the top folder. The name is as in the folder: 8 characters and 3, padded with
 * spaces, in capitals, such as "KERNEL  IMG". Returns its size, or 0 after logging why not.
 * `to` is written in whole words and blocks: up to `max` bytes, a multiple of 512. */
uint32_t fat_load(const char name[11], uint32_t *to, uint32_t max);

#endif
