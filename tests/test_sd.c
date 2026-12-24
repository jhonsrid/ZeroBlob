// SPDX-License-Identifier: GPL-2.0-only
/*
 * src/vpu/sd.c with a model of the SDHOST controller and a card. The model is written from
 * Linux's drivers/mmc/host/bcm2835.c and the SD specification, not from watching a real one, so
 * this finds mistakes in our logic, and not in what we believe about the hardware.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "hw.h"
#include "sd.h"

uint32_t core_hz = 250000000;

#define BLOCKS  2000u

static bool verbose;
static uint32_t us, reads_of_time;

/* The card. */
static bool sdhc, card_four, no_four_support, app, transferring, powered;
static uint32_t next_block, busy_polls;
/* The controller. */
static uint32_t arg, hbct, hblc, hcfg, status, cmd, reply;
static uint32_t state, blocks_left, word, fifo[16], fifo_count;
static bool forced;
/* What to do wrong: at this command 17 or 18, counting from 1. */
static int fault_at, fault_count, transfers;
static enum { CRC, STALL, REFUSE } fault;
static bool faulty;
static unsigned count18, count17, count12;

static uint32_t content(uint32_t block, uint32_t w) { return block * 0x9E3779B1u ^ w * 0x01000193u; }

void fw_log(const char *fmt, ...)
{
    if (!verbose)
        return;
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
}
uint32_t now_us(void) { return reads_of_time++ % 4 ? us : ++us; }
void wait_us(uint32_t n) { us += n + 1; }

static void fill(void)
{
    while (state == 2 && fifo_count < 16) {
        if (faulty && fault == STALL && word == 60)
            return;
        if (card_four != !!(hcfg & 4)) {        /* the two disagree about the data lines */
            status |= 0x20;
            return;
        }
        fifo[fifo_count++] = content(next_block, word++);
        if (word == 128) {
            word = 0;
            next_block++;
            if (faulty && fault == CRC && blocks_left == 1)
                status |= 0x20;
            if (!--blocks_left)
                state = 4;                      /* waiting to be pushed */
        }
    }
}

static void do_command(uint32_t v)
{
    uint32_t n = v & 0x3F;
    bool is_app = app;
    app = false;
    cmd = v & ~0x8000u;
    if (transferring && n != 12 && n != 0) {    /* the card is still sending */
        cmd |= 0x4000;
        status |= 0x40;
        return;
    }
    switch (n) {
    case 0: transferring = card_four = false; break;
    case 8: reply = arg; break;
    case 55: app = true; break;
    case 41:
        assert(is_app);
        reply = (busy_polls ? busy_polls--, 0 : 1u << 31) | (sdhc ? 1u << 30 : 0);
        cmd |= 0x4000;
        status |= 0x10;
        break;
    case 6:
        assert(is_app);
        if (no_four_support && arg == 2) {
            cmd |= 0x4000;
            status |= 0x40;
        } else {
            card_four = arg == 2;
        }
        break;
    case 3: reply = 0x12340000; break;
    case 17: case 18:
        assert(v & 0x40);
        assert(hbct == 512 && hblc >= 1 && hblc <= 511 && (n == 18 || hblc == 1));
        assert(state <= 1);                     /* ready, */
        assert(!fifo_count);                    /* and nothing left over */
        assert(sdhc || arg % 512 == 0);
        n == 17 ? count17++ : count18++;
        transfers++;
        faulty = fault_at && transfers >= fault_at && transfers < fault_at + fault_count;
        if (faulty && fault == REFUSE) {
            cmd |= 0x4000;
            status |= 0x40;
            break;
        }
        next_block = sdhc ? arg : arg / 512;
        assert(next_block + hblc <= BLOCKS);
        blocks_left = hblc;
        word = 0;
        state = 2;
        transferring = n == 18;
        break;
    case 12:
        count12++;
        if (!transferring) {
            cmd |= 0x4000;
            status |= 0x40;
        }
        transferring = false;
        break;
    }
}

uint32_t reg_read(uint32_t r)
{
    now_us();
    fill();
    switch (r) {
    case 0x7E202000: return cmd;
    case 0x7E202010: return reply;
    case 0x7E202020: return status;
    case 0x7E202034: return state | fifo_count << 4;
    case 0x7E202040: {
        assert(fifo_count);
        uint32_t v = fifo[0];
        memmove(fifo, fifo + 1, --fifo_count * 4);
        return v;
    }
    default: return 0;
    }
}

void reg_write(uint32_t r, uint32_t v)
{
    switch (r) {
    case 0x7E202000: if (v & 0x8000) { assert(powered); do_command(v); } break;
    case 0x7E202004: arg = v; break;
    case 0x7E202020: status &= ~v; break;
    case 0x7E202030: powered = v & 1; break;
    case 0x7E202034: if (v & 1u << 19) { state = 1; forced = true; } break;
    case 0x7E202038: hcfg = v; break;
    case 0x7E20203C: hbct = v; break;
    case 0x7E202050: hblc = v; break;
    }
}

static uint32_t to[BLOCKS * 128 + 1];
static bool right(uint32_t block, uint32_t count)
{
    for (uint32_t i = 0; i < count * 128; i++)
        if (to[i] != content(block + i / 128, i % 128))
            return false;
    return to[count * 128] == 0xDEADBEEF;       /* and no further */
}
static bool read(uint32_t block, uint32_t count)
{
    memset(to, 0, sizeof to);
    to[count * 128] = 0xDEADBEEF;
    transfers = count17 = count18 = count12 = 0;
    return sd_read(block, count, to);
}
static void start(bool hc, bool one_line)
{
    sdhc = hc;
    no_four_support = one_line;
    busy_polls = 3;
    fault_at = state = fifo_count = 0;
    transferring = card_four = false;
    assert(sd_init());
    assert(card_four == !one_line && !!(hcfg & 4) == !one_line);
}

int main(int argc, char **argv)
{
    (void)argv;
    verbose = argc > 1;
    for (int kind = 0; kind < 4; kind++) {
        start(kind & 1, kind & 2);
        static const uint32_t sizes[] = { 1, 2, 3, 255, 256, 257, 511, 512, 513, 1999 };
        for (unsigned i = 0; i < sizeof sizes / 4; i++)
            assert(read(1, sizes[i]) && right(1, sizes[i]));
        assert(read(7, 600) && count18 == 3 && count12 == 3 && !count17);
    }
    start(true, false);
    for (fault = CRC; fault <= REFUSE; fault++) {
        for (fault_at = 1; fault_at <= 3; fault_at++) {
            fault_count = 1;                    /* once: try again */
            assert(read(5, 600) && right(5, 600) && count18 == 4);
        }
        fault_at = 1;
        fault_count = 3;                        /* every try at many: one at a time */
        assert(read(5, 10) && right(5, 10));
        fault_count = 1000;                     /* always */
        assert(!read(5, 10));
        fault_at = 0;                           /* and it's usable afterwards */
        assert(read(9, 300) && right(9, 300));
    }
    assert(forced);
    puts("sd: all right");
    return 0;
}
