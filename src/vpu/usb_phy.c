// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * From lk-overlay (platform/bcm28xx/usb-phy/phy.c; Copyright (c) 2017 Authors of
 * rpi-open-firmware), as a host. What the PHY's registers mean isn't documented.
 */
#include "usb_phy.h"
#include "hw.h"

#define USB_MDIO_CONTROL    0x7E980080
#define   MDIO_CLOCK            (1u << 18)
#define   MDIO_BUSY             (1u << 31)
#define USB_MDIO_DATA       0x7E980084
#define   MDIO_WRITE            0x50020000u
#define   MDIO_READ             0x60020000u
#define USB_VBUS            0x7E980088
#define   VBUS_AXI_PRIORITY(n)  ((uint32_t)(n) << 16)

static bool send(uint32_t word)
{
    reg_write(USB_MDIO_DATA, word);
    return reg_wait(USB_MDIO_CONTROL, MDIO_BUSY, 0, 10000);
}

/* A preamble, the request, then a write that does nothing, which the chip needs. */
static bool request(uint32_t type, unsigned reg, uint32_t value)
{
    return send(0xFFFFFFFF) && send(type | (reg & 0x1F) << 18 | value) && send(0);
}

struct phy_write { uint8_t reg; uint16_t value; };

static bool write_all(const struct phy_write *w, unsigned count)
{
    for (; count--; w++)
        if (!request(MDIO_WRITE, w->reg, w->value)) {
            fw_log("usb: the PHY is stuck at register %02x\n", w->reg);
            return false;
        }
    return true;
}

bool usb_phy_on(void)
{
    static const struct phy_write first[] = {
        { 0x15, 0x0110 }, { 0x19, 0x0004 }, { 0x18, 0x0010 }, { 0x1D, 0x0004 },
        { 0x17, 0x1632 },                   /* for the 19.2 MHz crystal */
    };
    /* The originals of the ones at 0, 2 and 4 are 0x20, 0x22 and 0x24, of which the PHY only
     * ever sees five bits. */
    static const struct phy_write second[] = {
        { 0x1E, 0x8000 }, { 0x1D, 0x5000 }, { 0x19, 0xC004 }, { 0x00, 0x1C2F },
        { 0x02, 0x0100 }, { 0x04, 0x0010 }, { 0x19, 0x0004 },
    };

    reg_write(USB_MDIO_CONTROL, MDIO_CLOCK);
    wait_us(1000);
    if (!write_all(first, sizeof(first) / sizeof(first[0])))
        return false;

    uint32_t status = 0;
    for (int tries = 0; tries < 20; tries++) {
        if (!request(MDIO_READ, 0x1B, 0))
            return false;
        status = reg_read(USB_MDIO_CONTROL) & 0xFFFF;
        if (!(status & 1u << 7))
            break;
    }
    reg_write(USB_VBUS, reg_read(USB_VBUS) & ~(1u << 7));
    if (!write_all(second, sizeof(second) / sizeof(second[0])))
        return false;

    /* Without this priority on the memory bus, lk-overlay found data silently corrupted. */
    reg_write(USB_VBUS, (reg_read(USB_VBUS) & ~VBUS_AXI_PRIORITY(0xF)) | VBUS_AXI_PRIORITY(0xD));
    wait_us(300);
    fw_log("usb: PHY on, status %04x, VBUS %08x\n", (unsigned)status,
           (unsigned)reg_read(USB_VBUS));
    return true;
}
