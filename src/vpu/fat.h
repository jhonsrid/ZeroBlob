// SPDX-License-Identifier: GPL-2.0-only
/* Loading files from the card's first FAT16 or FAT32 partition. */
#ifndef FAT_H
#define FAT_H

#include <stdbool.h>
#include <stdint.h>

/* Find the partition. */
bool fat_init(void);
/* Its number, from 1; or 0 if the card has no partition table. */
uint32_t fat_partition(void);

struct fat_file {
    uint32_t cluster, size;
};

/* Find a file, such as "overlays/dwc2.dtbo": from the top folder, in capitals or not, by its long or
 * short name. False if there isn't one. Names that aren't ASCII are never found. */
bool fat_open(const char *path, struct fat_file *file);
/* Load all of it. Returns its size, or 0 after logging why not. `to` is written in whole blocks: up
 * to `max` bytes, a multiple of 512. */
uint32_t fat_read(const struct fat_file *file, uint32_t *to, uint32_t max);
/* Both. */
uint32_t fat_load(const char *path, uint32_t *to, uint32_t max);

#endif
