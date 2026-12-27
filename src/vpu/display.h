// SPDX-License-Identifier: GPL-2.0-only
/* config.txt's options for HDMI: which mode, and how. */
#ifndef DISPLAY_H
#define DISPLAY_H

/* Read them, while the SD card can still be, and tell screen.c and hdmi.c. */
void display_configure(void);

/* The same for Linux's command line, as "video=..." and a space; or "". Linux chooses the mode for itself
 * unless there's one in config.txt; and always with disable_fw_kms_setup=1, which Raspberry Pi OS has. */
const char *display_for_linux(void);

#endif
