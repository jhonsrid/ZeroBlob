// SPDX-License-Identifier: GPL-2.0-only
/*
 * The SD card, on the BCM2835's own controller, "SDHOST". (The OS uses the other one, "EMMC":
 * it moves the pins over and starts the card again.) From Linux, drivers/mmc/host/bcm2835.c,
 * and lk-overlay, platform/bcm28xx/sdhost.
 *
 * Kept simple: one data line, one block at a time, and the processor copies. That's about 2 MB
 * a second, and the kernel is 100 KB.
 */
#include "sd.h"
#include "core.h"
#include "hw.h"

#define GPFSEL4         0x7E200010
#define GPFSEL5         0x7E200014
#define GPPUD           0x7E200094
#define GPPUDCLK1       0x7E20009C

#define SDHOST          0x7E202000
#define SDCMD           (SDHOST + 0x00)
#define   CMD_NEW           0x8000u
#define   CMD_FAILED        0x4000u
#define   CMD_BUSY          0x0800u         /* the card may be busy afterwards */
#define   CMD_NO_REPLY      0x0400u
#define   CMD_LONG_REPLY    0x0200u
#define   CMD_READ          0x0040u
#define SDARG           (SDHOST + 0x04)
#define SDTOUT          (SDHOST + 0x08)
#define SDCDIV          (SDHOST + 0x0C)
#define SDRSP0          (SDHOST + 0x10)
#define SDHSTS          (SDHOST + 0x20)
#define   HSTS_CRC7         0x10u
#define   HSTS_ERRORS       0xF8u
#define   HSTS_CLEAR        0x7F8u
#define SDVDD           (SDHOST + 0x30)
#define SDEDM           (SDHOST + 0x34)
#define   EDM_STATE         0xFu
#define   EDM_IDENTIFYING   0u
#define   EDM_READY         1u
#define   EDM_READ_WAIT     4u
#define   EDM_FIFO(v)       ((v) >> 4 & 0x1F)
#define   EDM_FORCE_READY   (1u << 19)
#define   EDM_THRESHOLDS    (0x1Fu << 14 | 0x1Fu << 9)
#define   EDM_THRESHOLD_4   (4u << 14 | 4u << 9)
#define SDHCFG          (SDHOST + 0x38)
#define   HCFG_SLOW_CARD    (1u << 3)
#define   HCFG_WIDE_INTERNAL (1u << 1)
#define SDHBCT          (SDHOST + 0x3C)
#define SDDATA          (SDHOST + 0x40)
#define SDHBLC          (SDHOST + 0x50)

#define OCR_READY       (1u << 31)
#define OCR_BIG         (1u << 30)          /* over 2 GB: addressed in blocks, not bytes */
#define OCR_3V3         0x00FF8000u

static bool big;

/* The card's clock is the core's / (n + 2). */
static void set_clock(uint32_t hz) { reg_write(SDCDIV, (CORE_HZ + hz - 1) / hz - 2); }

/* Send a command. `reply`, if any, gets the first word. */
static bool command(uint32_t number, uint32_t flags, uint32_t argument, uint32_t *reply)
{
    if (!reg_wait(SDCMD, CMD_NEW, 0, 500000)) {
        fw_log("sd: the controller is stuck before command %u\n", (unsigned)number);
        return false;
    }
    reg_write(SDHSTS, HSTS_CLEAR);
    reg_write(SDARG, argument);
    reg_write(SDCMD, number | flags | CMD_NEW);
    if (!reg_wait(SDCMD, CMD_NEW, 0, 1000000)) {
        fw_log("sd: command %u didn't finish\n", (unsigned)number);
        return false;
    }
    if (reg_read(SDCMD) & CMD_FAILED) {
        uint32_t status = reg_read(SDHSTS);
        reg_write(SDHSTS, HSTS_CLEAR);
        if (number != 41 || (status & HSTS_ERRORS) != HSTS_CRC7) {  /* 41's reply has no CRC */
            fw_log("sd: command %u failed (%03x)\n", (unsigned)number, (unsigned)status);
            return false;
        }
    }
    if (reply)
        *reply = reg_read(SDRSP0);
    return true;
}

static void connect_pins(void)
{
    /* GPIO 48-53 to SDHOST (ALT0), pulled up except the clock (48). 47 is the LED. */
    reg_write(GPFSEL4, (reg_read(GPFSEL4) & ~(077u << 24)) | 044u << 24);
    reg_write(GPFSEL5, (reg_read(GPFSEL5) & ~07777u) | 04444u);
    reg_write(GPPUD, 2);
    wait_us(5);
    reg_write(GPPUDCLK1, 0x1Fu << (49 - 32));
    wait_us(5);
    reg_write(GPPUD, 0);
    reg_write(GPPUDCLK1, 0);
}

bool sd_init(void)
{
    connect_pins();
    reg_write(SDVDD, 0);
    reg_write(SDCMD, 0);
    reg_write(SDARG, 0);
    reg_write(SDTOUT, 0xF00000);
    reg_write(SDCDIV, 0);
    reg_write(SDHSTS, HSTS_CLEAR);
    reg_write(SDHCFG, 0);
    reg_write(SDHBCT, 0);
    reg_write(SDHBLC, 0);
    reg_write(SDEDM, (reg_read(SDEDM) & ~EDM_THRESHOLDS) | EDM_THRESHOLD_4);
    wait_us(20000);
    reg_write(SDVDD, 1);
    wait_us(20000);
    reg_write(SDHCFG, HCFG_SLOW_CARD | HCFG_WIDE_INTERNAL);
    set_clock(400000);
    wait_us(2000);

    uint32_t reply, address;
    if (!command(0, CMD_NO_REPLY, 0, 0))
        return false;
    bool version2 = command(8, 0, 0x1AA, &reply) && (reply & 0xFFF) == 0x1AA;
    uint32_t start = now_us();
    for (;;) {
        if (!command(55, 0, 0, 0) ||
            !command(41, 0, OCR_3V3 | (version2 ? OCR_BIG : 0), &reply))
            return false;
        if (reply & OCR_READY)
            break;
        if (now_us() - start > 2000000) {
            fw_log("sd: the card stayed busy (%08x)\n", (unsigned)reply);
            return false;
        }
        wait_us(10000);
    }
    big = reply & OCR_BIG;
    if (!command(2, CMD_LONG_REPLY, 0, 0) || !command(3, 0, 0, &address) ||
        !command(7, CMD_BUSY, address & 0xFFFF0000, 0) || !command(16, 0, SD_BLOCK, 0))
        return false;
    set_clock(25000000);
    fw_log("sd: card started, %s\n", big ? "SDHC" : "SDSC");
    return true;
}

static bool read_once(uint32_t block, uint32_t *to)
{
    reg_write(SDHBCT, SD_BLOCK);
    reg_write(SDHBLC, 1);
    if (!command(17, CMD_READ, big ? block : block * SD_BLOCK, 0))
        return false;

    uint32_t start = now_us(), got = 0;
    while (got < SD_BLOCK / 4) {
        uint32_t ready = EDM_FIFO(reg_read(SDEDM));
        for (; ready && got < SD_BLOCK / 4; ready--)
            to[got++] = reg_read(SDDATA);
        if (now_us() - start > 500000)
            break;
    }
    /* Wait for the CRC to be checked; it then needs a push to be ready for the next command. */
    uint32_t state;
    start = now_us();
    do
        state = reg_read(SDEDM) & EDM_STATE;
    while (state != EDM_IDENTIFYING && state != EDM_READY && state != EDM_READ_WAIT &&
           now_us() - start < 100000);
    if (state != EDM_IDENTIFYING && state != EDM_READY)
        reg_set(SDEDM, EDM_FORCE_READY);

    uint32_t status = reg_read(SDHSTS);
    if (got == SD_BLOCK / 4 && !(status & HSTS_ERRORS))
        return true;
    fw_log("sd: block %u: got %u words, status %03x, state %u\n", (unsigned)block,
           (unsigned)got, (unsigned)status, (unsigned)state);
    return false;
}

bool sd_read(uint32_t block, uint32_t *to)
{
    for (int tries = 0; tries < 3; tries++)
        if (read_once(block, to))
            return true;
    return false;
}
