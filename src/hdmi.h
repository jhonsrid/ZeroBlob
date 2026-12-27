// SPDX-License-Identifier: GPL-2.0-only
/* HDMI output: the screen's timing, and the encoder. */
#ifndef HDMI_H
#define HDMI_H

#include <stdbool.h>
#include <stdint.h>
#include "scaler.h"

struct video_mode {
    const char *name;
    uint32_t pixel_khz;
    uint16_t width, h_front, h_sync, h_back;
    uint16_t height, v_front, v_sync, v_back;
    bool h_positive, v_positive;    /* the sync signals */
    uint8_t vic;                /* its number in the CEA-861 standard, or 0 */
};

extern const struct video_mode video_modes[];
extern const unsigned video_mode_count;
/* By height; NULL if there isn't one. */
const struct video_mode *video_mode_find(uint32_t height);
/* By config.txt's hdmi_group (1 for TVs, 2 for monitors) and hdmi_mode; NULL if we can't make it. */
const struct video_mode *video_mode_number(uint32_t group, uint32_t number);
/* Can the clocks and registers do it? */
bool video_mode_possible(const struct video_mode *m);
/* To the nearest one a second. */
uint32_t video_mode_hz(const struct video_mode *m);

/* How to send the picture, from the next hdmi_on. All 0 is as the mode usually is. */
struct hdmi_format {
    bool dvi;                       /* no infoframes, nor sound */
    enum { HDMI_COLOURS_USUAL, HDMI_COLOURS_LIMITED, HDMI_COLOURS_FULL } colours;   /* 16 to 235, or 0 to 255 */
};
extern struct hdmi_format hdmi_format;

/* How much to turn off, or on again. Each includes the ones before it. */
enum hdmi_depth {
    HDMI_PICTURE,       /* the scaler, timing and encoder: enough if the mode is the same */
    HDMI_PIXEL_CLOCK,   /* enough to change mode */
    HDMI_POWER,         /* everything */
};

void hdmi_off(enum hdmi_depth depth);
/* Show `s`, in HDMI mode (so that it can carry sound) unless hdmi_format says DVI, after hdmi_off to the same depth (or
 * from power on, with HDMI_POWER). False if something didn't respond, after logging what. */
bool hdmi_on(enum hdmi_depth depth, const struct video_mode *mode, const struct surface *s);

/* Black, with everything still running; or the picture again. */
void hdmi_blank(bool blank);
/* Set how hard the PHY drives the cable. Linux leaves this to us. */
void hdmi_phy_drive(void);

#endif
