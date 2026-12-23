// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef USB_PHY_H
#define USB_PHY_H

#include <stdbool.h>

/* Set up the USB transceiver, which OSes leave to the firmware: without it, a device is noticed
 * but never answers. After peripherals_power_on. False if it doesn't respond. */
bool usb_phy_on(void);

#endif
