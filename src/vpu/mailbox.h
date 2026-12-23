// SPDX-License-Identifier: GPL-2.0-only
/*
 * The mailbox: the ARM's requests to the firmware. Each is the address of a message made of
 * "property tags": https://github.com/raspberrypi/firmware/wiki/Mailbox-property-interface
 */
#ifndef MAILBOX_H
#define MAILBOX_H

#include <stdbool.h>
#include <stdint.h>

/* Answer a request, if there is one within timeout_us. */
bool mailbox_serve(uint32_t timeout_us);

/* Fill in the answers in a message of up to `max` words. */
void property_message(volatile uint32_t *message, uint32_t max);

#endif
