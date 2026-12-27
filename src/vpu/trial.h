// SPDX-License-Identifier: GPL-2.0-only
/*
 * Trying settings that may not work, without having to take the card out if they don't. A reboot into
 * "partition 62" reads trial.txt in place of config.txt, once; and if there's a trial.bin (`make
 * build/trial.bin`), that takes over from this second stage first. The watchdog restarts the Pi if anything
 * hangs, or after trial_seconds (60), and then it starts as usual.
 */
#ifndef TRIAL_H
#define TRIAL_H

#include <stdbool.h>

bool trial_begin(void);         /* first of all. Is this one? */
void trial_other_stage(void);   /* once files can be read: go to trial.bin, if it's there */
void trial_check(void);         /* at least every 15 seconds: we haven't hung */

#endif
