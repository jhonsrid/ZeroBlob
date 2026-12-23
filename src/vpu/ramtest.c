// SPDX-License-Identifier: GPL-2.0-only
#include "ramtest.h"
#include "hw.h"
#include "led.h"
#include "sdram.h"

#define LINES_START (1u << 20)

static unsigned errors;
unsigned ramtest_first;

unsigned ramtest_kind(uint32_t address, bool wrong_again)
{
    return (address < 128 * 1024 ? 1 : 3) + !wrong_again;
}

static volatile uint32_t *ram(uint32_t address)
{
    return (volatile uint32_t *)(RAM_UNCACHED | address);
}

static void check(uint32_t address, uint32_t want)
{
    uint32_t got = *ram(address);
    if (got == want)
        return;
    uint32_t again = *ram(address);
    if (!errors)
        ramtest_first = ramtest_kind(address, again != want);
    if (errors++ < 16)
        fw_log("  %08x: wrote %08x, read %08x, then %08x\n", (unsigned)address, (unsigned)want,
               (unsigned)got, (unsigned)again);
}

bool ramtest_lines(void)
{
    errors = 0;
    for (unsigned bit = 0; bit < 32; bit++) {
        *ram(LINES_START) = 1u << bit;
        *ram(LINES_START + 4) = ~(1u << bit);
        check(LINES_START, 1u << bit);
        check(LINES_START + 4, ~(1u << bit));
    }
    /* Something different at each distance: a wrong idea of the chip's layout mixes them up. */
    for (unsigned bit = 2; bit < 29; bit++)
        *ram(LINES_START + (1u << bit) % (RAM_SIZE - LINES_START)) = 0xA5000000 | bit;
    *ram(LINES_START) = 0x5A5A5A5A;
    check(LINES_START, 0x5A5A5A5A);
    for (unsigned bit = 2; bit < 29; bit++)
        check(LINES_START + (1u << bit) % (RAM_SIZE - LINES_START), 0xA5000000 | bit);
    return !errors;
}

bool ramtest_range(uint32_t start, uint32_t end, uint32_t seed)
{
    errors = 0;
    for (int checking = 0; checking < 2; checking++) {
        for (uint32_t a = start; a < end; a += 32) {
            volatile uint32_t *p = ram(a);
            uint32_t v = (a * 0x9E3779B1u) ^ seed;
            if (!checking) {
                p[0] = v;     p[1] = ~v;     p[2] = v + 2; p[3] = ~v + 3;
                p[4] = v + 4; p[5] = ~v + 5; p[6] = v + 6; p[7] = ~v + 7;
            } else if (p[0] != v || p[1] != ~v || p[2] != v + 2 || p[3] != ~v + 3 ||
                       p[4] != v + 4 || p[5] != ~v + 5 || p[6] != v + 6 || p[7] != ~v + 7) {
                unsigned before = errors;
                for (uint32_t i = 0; i < 8; i++)
                    check(a + i * 4, (i & 1 ? ~v : v) + (i > 1 ? i : 0));
                if (errors == before) {
                    if (!errors)
                        ramtest_first = ramtest_kind(a, false);
                    if (errors++ < 16)
                        fw_log("  %08x: wrong, then right\n", (unsigned)a);
                }
            }
            if (!(a & 0x3FFFFF))
                led(a >> 22 & 1);               /* every 4 MB */
        }
    }
    led(false);
    if (errors)
        fw_log("  %u errors\n", errors);
    return !errors;
}
