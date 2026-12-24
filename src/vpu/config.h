// SPDX-License-Identifier: GPL-2.0-only
/*
 * config.txt: https://www.raspberrypi.com/documentation/computers/config_txt.html
 * This reads the file and its [filters]. What each option does is up to whatever asks for it.
 */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stdint.h>

/* What the filters ask about. The functions are only called if a filter needs them. */
struct config_board {
    uint32_t serial;
    uint32_t type;                          /* from the revision: 9 for a Zero */
    uint32_t partition;                     /* that a reboot asked for */
    uint32_t boot_partition;                /* that this file is on */
    uint32_t (*customer_otp)(uint32_t row);
    bool (*pin)(uint32_t pin);
    const char *(*screen_name)(void);       /* such as "DEL-DELL_U2422H"; "" if there's none */
    /* For "include". The text has to last until config_parse returns. */
    const char *(*file)(const char *name, uint32_t *length);
};

void config_parse(const char *text, uint32_t length, const struct config_board *board);

/* The value of an option; the last, if there are several. NULL if it isn't there. */
const char *config_text(const char *name);
/* The same, as a number; `otherwise` if it isn't there or isn't one. */
int32_t config_number(const char *name, int32_t otherwise);
/* For options that can be given many times: each in turn, then NULL. Start with *at = 0. */
const char *config_each(const char *name, uint32_t *at);
/* Those that nothing has asked for: a mistake, not for this model, or something we can't do. */
void config_log_unused(void);

/* A number at the start of some text: decimal, or hex with 0x. Moves on past it. */
bool config_parse_number(const char **text, int32_t *number);

#endif
