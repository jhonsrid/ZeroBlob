// SPDX-License-Identifier: GPL-2.0-only
/*
 * The hardware video scaler (HVS): reads a framebuffer from memory, scales it, and feeds it
 * to the screen's pixel valve. Channel 1 is the one wired to HDMI.
 */
#ifndef SCALER_H
#define SCALER_H

#include <stdbool.h>
#include <stdint.h>

/* A picture in memory: RGB565, or words of 0x__RRGGBB. */
struct surface {
    uint32_t address;           /* as the GPU sees it */
    uint32_t width, height;
    uint32_t pitch;             /* bytes from one row to the next */
    uint32_t depth;             /* 16 or 32 bits to a pixel */
};

/* Set up the scaler itself, once, from power on: Broadcom's firmware does this too. */
void scaler_init(void);

/* Fill a screen of this size with the surface. The channel must be off. */
void scaler_on(const struct surface *s, uint32_t screen_width, uint32_t screen_height);
/* Change to another surface, from the next frame, with the channel on. */
void scaler_change(const struct surface *s, uint32_t screen_width, uint32_t screen_height);
void scaler_off(void);
/* 0 to 63, then round again. */
uint32_t scaler_frame_count(void);

#endif
