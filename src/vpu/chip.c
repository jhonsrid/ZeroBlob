// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The "one time programmable" memory. The way to read it is from lk-overlay,
 * platform/bcm28xx/otp/otp.c, and the order is from rpi-open-firmware's firmware/otp_asm.s.
 *
 * What's written there can never be undone. Writing takes other commands, after a sequence that
 * allows them. None of that is here, and it should stay that way: the only values that this ever
 * writes to the control register are 0 and "start", which is a read.
 */
#include "chip.h"
#include "hw.h"

#define OTP_CONFIG      0x7E20F004
#define OTP_CONTROL_LOW 0x7E20F008
#define   CONTROL_START     1u          /* the command is in the bits above, and 0 is to read */
#define OTP_CONTROL_HIGH 0x7E20F00C
#define OTP_STATUS      0x7E20F010
#define   STATUS_DONE       1u
#define OTP_DATA        0x7E20F018
#define OTP_ADDRESS     0x7E20F01C

#define ROW_SERIAL      28u
#define ROW_NOT_SERIAL  29u             /* the same, inverted */
#define ROW_REVISION    30u
#define ROW_REVISION_MORE 33u
#define ROW_CUSTOMER    36u

#define ZERO_1_3        0x00900093u

static uint32_t status_before, status_after;

/* "Done" is only for a read that has been started, so there's nothing to wait for before that. The memory
 * has a slow clock (4.8 MHz): it gets time to see each change. */
static uint32_t otp_read(uint32_t row)
{
    reg_write(OTP_CONFIG, 3);
    wait_us(2);
    reg_write(OTP_CONTROL_HIGH, 0);
    reg_write(OTP_CONTROL_LOW, 0);
    wait_us(2);
    reg_write(OTP_CONFIG, 2);

    reg_write(OTP_ADDRESS, row);
    wait_us(2);
    status_before = reg_read(OTP_STATUS);
    reg_write(OTP_CONTROL_LOW, CONTROL_START);
    wait_us(2);
    bool ok = reg_wait(OTP_STATUS, STATUS_DONE, STATUS_DONE, 1000);
    status_after = reg_read(OTP_STATUS);
    uint32_t value = ok ? reg_read(OTP_DATA) : 0;

    reg_write(OTP_CONTROL_LOW, 0);
    wait_us(2);
    reg_write(OTP_CONFIG, 0);
    if (!ok)
        fw_log("chip: can't read row %u (status %08x)\n", (unsigned)row, (unsigned)status_after);
    return value;
}

uint32_t chip_serial(void)
{
    uint32_t serial = otp_read(ROW_SERIAL);
    return serial == ~otp_read(ROW_NOT_SERIAL) ? serial : 0;
}

bool chip_fault(uint32_t why[CHIP_FAULT])
{
    if (chip_serial())
        return false;
    why[2] = otp_read(ROW_SERIAL) ^ ~otp_read(ROW_NOT_SERIAL);
    why[3] = otp_read(ROW_REVISION);
    why[0] = status_before;
    why[1] = status_after;
    return true;
}

uint32_t chip_revision(void)
{
    static uint32_t revision;
    if (!revision) {
        revision = otp_read(ROW_REVISION) & 0x00FFFFFF;
        if (!(revision & 1u << 23)) {   /* the kind that says what the board is */
            fw_log("chip: revision %08x makes no sense\n", (unsigned)revision);
            revision = ZERO_1_3;
        }
    }
    return revision;
}

uint32_t chip_revision_more(void) { return otp_read(ROW_REVISION_MORE); }

uint32_t chip_customer_otp(uint32_t row) { return row < 8 ? otp_read(ROW_CUSTOMER + row) : 0; }
