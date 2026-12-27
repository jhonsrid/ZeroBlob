// SPDX-License-Identifier: GPL-2.0-only
#include "mailbox.h"
#include "arm.h"
#include "boot.h"
#include "chip.h"
#include "clocks.h"
#include "core.h"
#include "hw.h"
#include "power.h"
#include "screen.h"
#include "sdram.h"
#include "speed.h"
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

/* What `answer` returns when it has none: */
#define UNKNOWN     (-1)        /* we don't have that tag, or its buffer is too small */
#define NOT_NOW     (-2)        /* we do, but it didn't work */

/* Clocks, by the numbers that the tags use. Only two can be changed: the ARM's; and the pixel clock, once
 * the screen is Linux's. HDMI's own is always fast enough for any pixel
 * clock that Linux asks for on this chip. */
#define CLOCKS      15u
#define CLOCK_ARM   3u
#define CLOCK_PIXEL 9u
static uint32_t clock_hz(uint32_t id)
{
    switch (id) {
    case 1: return EMMC_HZ;
    case 2: return UART_HZ;
    case CLOCK_ARM: return arm_hz();
    case 5: return v3d_hz();
    case 4:                                 /* the core, and what we say runs at the same speed: */
    case 6:                                 /* H.264, */
    case 7:                                 /* the camera's processor, */
    case 11: return core_hz;                /* and HEVC, which isn't there; Broadcom's says the same */
    case 8: return SDRAM_HZ;
    case 9: return screen_pixel_hz();
    case 13: return HSM_HZ;                 /* HDMI's own */
    case 14: return 75000000;               /* Only on a Pi 4, but Linux wants an answer. */
    case 15: return 19200000;
    default: return 0;
    }
}

/* Voltages by number: the core's, and three for the RAM, which we never change. */
#define VOLTAGE_CORE    1u
#define RAM_MICROVOLTS  1200000u

/* Power that Linux asks for by the older numbers: the SD card and USB. */
static bool device_on(uint32_t id) { return id == 0 || (id == 3 && peripherals_powered()); }

/* And by the newer: remember what it asked for. What HDMI and USB need is on already, and stays on. */
static uint32_t domains;
#define DOMAIN_V3D  11u

static int text(volatile uint32_t *v, uint32_t words, const char *from)
{
    uint32_t length = 1;
    while (from[length - 1])
        length++;
    if (length > words * 4)
        return UNKNOWN;
    for (uint32_t i = 0; i < (length + 3) / 4; i++) {
        uint32_t w = 0;
        for (uint32_t j = 0; j < 4 && i * 4 + j < length; j++)
            w |= (uint32_t)(uint8_t)from[i * 4 + j] << j * 8;
        v[i] = w;
    }
    return (int)length;
}

/* Those with an answer of one word. */
static bool one_word(uint32_t tag, volatile uint32_t *v)
{
    switch (tag) {
    case 0x00000001: v[0] = FIRMWARE_DATE; return true;     /* our version: a date, in Unix time */
    case 0x00000002: v[0] = 1; return true;                 /* the usual kind, "start" */
    case 0x00010001: v[0] = 0; return true;                 /* the model: always 0 */
    case 0x00010002: v[0] = chip_revision(); return true;
    case 0x00030046: v[0] = speed_flags(); return true;   /* is it being slowed down? */
    case 0x00030064: v[0] = 0; return true;                 /* flags from a reboot */
    case 0x00060001: v[0] = 0x7FF5; return true;            /* the DMA channels that the ARM may use */
    default: return false;
    }
}

/* Those about one of several things: its number, then the answer. */
static int two_words(uint32_t tag, volatile uint32_t *v)
{
    const uint32_t id = v[0];
    switch (tag) {
    case 0x00010003:                        /* the MAC address: Raspberry Pi's, and our serial number */
    {
        uint32_t serial = chip_serial();
        v[0] = 0x00EB27B8 | (serial >> 16 & 0xFF) << 24;
        v[1] = (serial >> 8 & 0xFF) | (serial & 0xFF) << 8;
        return 6;
    }
    case 0x00010004:
        v[0] = chip_serial();
        v[1] = 0;
        return 8;
    case 0x00010005:                        /* the ARM's memory */
        v[0] = 0;
        v[1] = boot.arm_size;
        return 8;
    case 0x00010006:                        /* the GPU's */
        v[0] = boot.gpu_start;
        v[1] = RAM_SIZE - boot.gpu_start;
        return 8;
    case 0x00020001:                        /* is this on? */
        v[1] = device_on(id);
        return 8;
    case 0x00028001:                        /* turn it on: they always are, or don't exist */
        v[1] = device_on(id) ? 1 : 2;
        return 8;
    case 0x00020002:                        /* how long it takes, in microseconds */
        v[1] = 1;
        return 8;
    case 0x00030001:                        /* is this clock on? And turn it on or off */
    case 0x00038001:
        v[1] = clock_hz(id) ? 1 : id && id <= CLOCKS ? 0 : 2;
        return 8;
    case 0x00038002:                        /* change its rate: the answer is what it is now */
        if (id == CLOCK_PIXEL)
            screen_set_pixel_hz(v[1]);
        if (id == CLOCK_ARM)
            speed_request(v[1]);
        /* fall through */
    case 0x00030002:                        /* its rate */
        v[1] = clock_hz(id);
        return 8;
    case 0x00030047:                        /* as measured */
        v[1] = clock_hz(id);
        if (id == CLOCK_ARM && arm_measured_hz)
            v[1] = (uint32_t)((uint64_t)arm_measured_hz * arm_hz() / ARM_START_HZ);
        return 8;
    case 0x00030004:                        /* the most it can be, and the least */
    case 0x00030007:
    {
        bool most = tag == 0x00030004;
        v[1] = id == CLOCK_PIXEL ? (most ? PIXEL_MAX_HZ : 0) :
               id == CLOCK_ARM ? (most ? speed_most() : speed_least()) : clock_hz(id);
        return 8;
    }
    case 0x00030003:                        /* a voltage; or change it, which only the speed does */
    case 0x00038003:
        v[1] = id == VOLTAGE_CORE ? voltage_now() : RAM_MICROVOLTS;
        return 8;
    case 0x00030005:                        /* the most it can be, and the least */
        v[1] = id == VOLTAGE_CORE ? voltage_most() : RAM_MICROVOLTS;
        return 8;
    case 0x00030008:
        v[1] = id == VOLTAGE_CORE ? voltage_least() : RAM_MICROVOLTS;
        return 8;
    case 0x00030006:                        /* the temperature */
    {
        uint32_t t;
        if (!temperature(&t))
            return NOT_NOW;
        v[1] = t;
        return 8;
    }
    case 0x00038009:                        /* turbo: as fast as it can, or not */
        speed_request(v[1] ? speed_most() : speed_least());
        /* fall through */
    case 0x00030009:
        v[1] = speed_is_turbo();
        return 8;
    case 0x0003000A:                        /* where we slow the ARM down */
        v[1] = speed_hot();
        return 8;
    case 0x0003000B:                        /* the system timer */
        v[0] = reg_read(0x7E003004);
        v[1] = reg_read(0x7E003008);
        return 8;
    case 0x00030030:                        /* a power domain: is it on? */
        v[1] = id < 32 && domains >> id & 1;
        return 8;
    case 0x00038030:
        /* Refuse it, so that Linux doesn't touch it. */
        if (id == DOMAIN_V3D && !v3d_power(v[1] & 1))
            return UNKNOWN;
        if (id < 32)
            domains = (domains & ~(1u << id)) | (v[1] & 1) << id;
        return 8;
    case 0x00038042:                        /* the SD controller's clock */
        return 8;                           /* unchanged, which means that Linux should set it */
    default:
        return UNKNOWN;
    }
}

/* Answer one tag. Returns the answer's length in bytes, or one of those above. */
static int answer(uint32_t tag, volatile uint32_t *v, uint32_t words)
{
    switch (tag) {
    case 0x00000003:                        /* which version of Broadcom's source: none */
        for (uint32_t i = 0; i < 5 && words >= 5; i++)
            v[i] = 0;
        return words < 5 ? UNKNOWN : 20;
    case 0x00010007:                        /* all the clocks: what each comes from, and its number */
    {
        uint32_t n = words / 2 < CLOCKS ? words / 2 : CLOCKS;
        for (uint32_t i = 0; i < n; i++) {
            v[i * 2] = 0;
            v[i * 2 + 1] = i + 1;
        }
        return (int)n * 8;
    }
    case 0x00030020:                        /* the screen's EDID: which block, then a status, and it */
    case 0x00030023:                        /* with a screen's number first, in 6 bits of the first */
    {
        const uint8_t *edid = words < 34 ? 0 : screen_edid(v[0] & 0xFF);
        if (words < 34)
            return UNKNOWN;
        v[1] = edid ? 0 : 1;
        for (uint32_t i = 0; i < 32; i++)
            v[2 + i] = !edid ? 0 : edid[i * 4] | (uint32_t)edid[i * 4 + 1] << 8 |
                                   (uint32_t)edid[i * 4 + 2] << 16 | (uint32_t)edid[i * 4 + 3] << 24;
        return 136;
    }
    case 0x00030021:                        /* the customer's own numbers: the first, how many */
        if (words < 2 || v[1] > 8 || v[0] > 8 - v[1] || words < 2 + v[1])
            return UNKNOWN;
        for (uint32_t i = 0; i < v[1]; i++)
            v[2 + i] = chip_customer_otp(v[0] + i);
        return (int)(8 + v[1] * 4);
    case 0x00030066:                        /* Linux's own driver takes over the display */
        screen_release();
        return 0;
    case 0x00030048:                        /* Linux is about to reboot: nothing to do */
        return 0;
    case 0x00050001:
        return text(v, words, boot.command_line);
    }
    if (words >= 1 && one_word(tag, v))
        return 4;
    int n = words >= 2 ? two_words(tag, v) : UNKNOWN;
    return n == UNKNOWN ? screen_tag(tag, v, words) : n;
}

/* What an OS asks for in every frame: to show the other page, and wait for that. These aren't logged, as the
 * serial port takes 4 ms for it, and the OS waits for that too: a quarter of its time. */
static bool every_frame(uint32_t tag) { return tag == 0x00048009 || tag == 0x0004800E; }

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
        uint32_t words = m[at + 1] / 4 + (m[at + 1] % 4 != 0);
        if (words > size - at - 3) {
            m[1] = MESSAGE_BAD;
            return;
        }
        int n = answer(m[at], &m[at + 3], words);
        bool log = n < 0 || !every_frame(m[at]);
        if (log)
            fw_log("mailbox: tag %08x: ", (unsigned)m[at]);
        if (n >= 0) {
            m[at + 2] = TAG_ANSWERED | (uint32_t)n;
            for (uint32_t i = 0; log && i < (uint32_t)n / 4 && i < 8; i++)
                fw_log("%08x ", (unsigned)m[at + 3 + i]);
            if (log)
                fw_log("\n");
        } else {
            fw_log(n == UNKNOWN ? "not known\n" : "it didn't work\n");
            /* As Broadcom's does: it stops there. */
            if (n == UNKNOWN) {
                m[1] = MESSAGE_BAD;
                return;
            }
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
    if (address < boot.arm_size - 4096) {
        /* The same view of RAM as the ARM's, so that we see what it wrote. */
        volatile uint32_t *message = (volatile uint32_t *)(uintptr_t)(arm_ram | address);
        property_message(message, 1024);
        (void)message[1];                   /* it's been written before the ARM is told */
    } else {
        fw_log("mailbox: %08x isn't in the ARM's memory\n", (unsigned)request);
    }
    reg_wait(TO_ARM_STATUS, FULL, 0, 1000000);
    reg_write(TO_ARM, request);
    return true;
}
