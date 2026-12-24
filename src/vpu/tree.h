// SPDX-License-Identifier: GPL-2.0-only
/* The device tree that tells Linux what the board is, with config.txt's dtoverlay and dtparam. */
#ifndef TREE_H
#define TREE_H

#include <stdbool.h>
#include <stdint.h>

/* Where the work is done, before the kernel is loaded there. */
#define TREE_WORK       (34u << 20)
#define TREE_WORK_SIZE  (16u << 20)

/* Load this file, and change it as config.txt says. `overlays` is what goes before an overlay's
 * name. Returns the room that tree_put needs, or 0 if there's no tree. */
uint32_t tree_build(const char *file, const char *overlays);
/* Copy it to where the kernel will find it: a multiple of 8, in the ARM's RAM. */
void tree_put(uint32_t address, uint32_t room);
/* Say where the initramfs is. False if it couldn't. */
bool tree_initrd(uint32_t address, uint32_t start, uint32_t end);

/* The framebuffer that's already on the screen, so that Linux has somewhere to write from the
 * start. Only if its driver for our mailbox's framebuffer is off (vc4-kms-v3d does that): they would
 * both use it. Returns true if it's there. */
bool tree_screen(uint32_t address, uint32_t pixels, uint32_t width, uint32_t height, uint32_t pitch,
                 uint32_t depth);

#endif
