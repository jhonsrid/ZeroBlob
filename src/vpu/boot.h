// SPDX-License-Identifier: GPL-2.0-only
/* Finding and loading what the ARM runs, as config.txt says. */
#ifndef BOOT_H
#define BOOT_H

#include <stdbool.h>
#include <stdint.h>

#define COMMAND_LINE    1024u               /* Linux's limit on the ARM */

struct boot {
    uint32_t arm_size;                      /* the ARM's RAM */
    uint32_t gpu_start;                     /* the GPU's; it goes on to the end */
    uint32_t kernel, kernel_size;           /* 0 if it wasn't loaded */
    uint32_t initrd, initrd_size;           /* 0 if there's none */
    uint32_t tree, tree_size;               /* the device tree; 0 if there's none */
    bool stub;                              /* there's an "ARM stub" at 0, to run first */
    bool tags;                              /* if there's no tree, describe the board the old way */
    char command_line[COMMAND_LINE];
};
extern struct boot boot;
extern const char *boot_config_name;      /* "config.txt", unless this is a trial: see trial.h */

/* Read config.txt, if there is one. */
struct config_board;
void boot_configure(const struct config_board *board);
bool boot_has_config(void);
/* Load the kernel and whatever goes with it. False if there's no kernel. */
bool boot_load(void);
/* Read a file of text for config.txt's "include". */
const char *boot_text_file(const char *name, uint32_t *length);

/* The ARM's RAM, as we should use it before the ARM starts. */
void *arm_memory(uint32_t address);
/* The same, but through the cache, which is faster. Call cache_flush before using that part of the
 * RAM for anything else. */
void *boot_work_memory(uint32_t address);

#endif
