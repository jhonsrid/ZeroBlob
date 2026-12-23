// SPDX-License-Identifier: GPL-2.0-only
#include "mailbox.h"
#include "arm.h"
#include "cooling.h"
#include "core.h"
#include "hw.h"
#include "power.h"
#include "screen.h"
#include "sdram.h"
#include "temperature.h"
#include "uart.h"

#define TO_ARM          0x7E00B980
#define TO_ARM_STATUS   0x7E00B998
#define   FULL              (1u << 31)
#define FROM_ARM        0x7E00B9A0
#define FROM_ARM_STATUS 0x7E00B9B8
#define   EMPTY             (1u << 30)
#define CHANNEL_PROPERTY 8u

#define MESSAGE_OK      0x80000000u
#define MESSAGE_BAD     0x80000001u
#define TAG_ANSWERED    0x80000000u

/* Clocks, by the numbers that the tags use. */
static uint32_t clock_hz(uint32_t id)
{
    switch (id) {
    case 1: return EMMC_HZ;
    case 2: return UART_HZ;
    case 3: return arm_is_slow() ? ARM_HZ / 2 : ARM_HZ;
    case 4: return CORE_HZ;
    case 9: return screen_pixel_hz();
    default: return 0;
    }
}

/* Answer one tag. Returns the answer's length in bytes, or -1 if we don't know the tag. */
static int answer(uint32_t tag, volatile uint32_t *v, uint32_t words)
{
    switch (tag) {
    case 0x00000001:                        /* our version: a date, in Unix time */
        if (words < 1)
            return -1;
        v[0] = FIRMWARE_DATE;
        return 4;
    case 0x00010002:                        /* the board: a Zero 1.3, 512 MB */
        if (words < 1)
            return -1;
        v[0] = 0x00900093;
        return 4;
    case 0x00010005:                        /* the ARM's memory */
    case 0x00010006:                        /* the GPU's */
        if (words < 2)
            return -1;
        v[0] = tag == 0x00010005 ? 0 : ARM_RAM_SIZE;
        v[1] = tag == 0x00010005 ? ARM_RAM_SIZE : RAM_SIZE - ARM_RAM_SIZE;
        return 8;
    case 0x00028001:                        /* set power: the SD card and USB are always on */
        if (words < 2)
            return -1;
        v[1] = v[0] == 0 || (v[0] == 3 && peripherals_powered()) ? 1 : 2;           /* on; or "no such device" */
        return 8;
    case 0x00030002:                        /* a clock's rate, and as measured */
    case 0x00030047:
        if (words < 2)
            return -1;
        v[1] = clock_hz(v[0]);
        if (tag == 0x00030047 && v[0] == 3 && arm_measured_hz)
            v[1] = arm_is_slow() ? arm_measured_hz / 2 : arm_measured_hz;
        return 8;
    case 0x00030006:                        /* the temperature */
    {
        uint32_t t;
        if (words < 2 || !temperature(&t))
            return -1;
        v[1] = t;
        return 8;
    }
    case 0x0003000A:                        /* where we slow the ARM down */
        if (words < 2)
            return -1;
        v[1] = COOLING_HOT;
        return 8;
    case 0x00030046:                        /* is it being slowed down? */
        if (words < 1)
            return -1;
        v[0] = cooling_flags();
        return 4;
    case 0x00060001:                        /* the DMA channels that the ARM may use */
        if (words < 1)
            return -1;
        v[0] = 0x7FF5;
        return 4;
    default:
        return screen_tag(tag, v, words);
    }
}

void property_message(volatile uint32_t *m, uint32_t max)
{
    uint32_t size = m[0] / 4;
    if (size < 3 || size > max || m[1] != 0) {
        m[1] = MESSAGE_BAD;
        return;
    }
    /* Each tag: number, size of its buffer in bytes, request or answer, buffer. */
    uint32_t at = 2;
    while (at + 3 <= size && m[at]) {
        uint32_t words = (m[at + 1] + 3) / 4;
        if (words > size - at - 3) {
            m[1] = MESSAGE_BAD;
            return;
        }
        int n = answer(m[at], &m[at + 3], words);
        fw_log("mailbox: tag %08x: ", (unsigned)m[at]);
        if (n >= 0) {
            m[at + 2] = TAG_ANSWERED | (uint32_t)n;
            for (uint32_t i = 0; i < (uint32_t)n / 4; i++)
                fw_log("%08x ", (unsigned)m[at + 3 + i]);
            fw_log("\n");
        } else {
            fw_log("not known\n");
        }
        at += 3 + words;
    }
    m[1] = MESSAGE_OK;                      /* the message was; each tag speaks for itself */
}

bool mailbox_serve(uint32_t timeout_us)
{
    if (!reg_wait(FROM_ARM_STATUS, EMPTY, 0, timeout_us))
        return false;
    uint32_t request = reg_read(FROM_ARM);
    if ((request & 0xF) != CHANNEL_PROPERTY) {
        fw_log("mailbox: %08x is for a channel we don't have\n", (unsigned)request);
        return true;
    }
    uint32_t address = request & 0x3FFFFFF0;
    if (address < ARM_RAM_SIZE - 4096) {
        /* The same view of RAM as the ARM's, so that we see what it wrote. */
        volatile uint32_t *message = (volatile uint32_t *)(arm_ram | address);
        property_message(message, 1024);
        (void)message[1];                   /* it's been written before the ARM is told */
    } else {
        fw_log("mailbox: %08x isn't in the ARM's memory\n", (unsigned)request);
    }
    reg_wait(TO_ARM_STATUS, FULL, 0, 1000000);
    reg_write(TO_ARM, request);
    return true;
}
