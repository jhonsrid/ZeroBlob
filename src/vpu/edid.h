// SPDX-License-Identifier: GPL-2.0-only
/* What the screen says that it can show. */
#ifndef EDID_H
#define EDID_H

#include <stdbool.h>
#include <stdint.h>
#include "hdmi.h"

#define EDID_BLOCK 128u

/* Ask the screen for its description, over the HDMI cable: the first block, and the second if
 * there is one. Returns how many it got. */
unsigned edid_read(uint8_t edid[2 * EDID_BLOCK]);

/* The same for one from elsewhere, of this length: how many blocks are good? */
unsigned edid_check(const uint8_t *edid, uint32_t length);

/* No mode with a faster pixel clock than this is chosen. */
extern uint32_t edid_most_khz;
/* The mode it prefers, if we can make it; or else the biggest that it lists and we can. */
const struct video_mode *edid_choose(const uint8_t *edid, unsigned blocks);

/* The screen's name, as config.txt's [EDID=...] has it: such as "DEL-DELL_U2422H". Empty if there's no
 * screen or it doesn't say. */
#define EDID_NAME 18u
void edid_name(const uint8_t *edid, unsigned blocks, char name[EDID_NAME]);

#endif
