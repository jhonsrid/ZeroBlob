// SPDX-License-Identifier: GPL-2.0-only
/* src/vpu/chip.c, with a model of the one time programmable memory in which nothing is ever "done" until a
 * read has been started, and for a while after that. Does it get the right rows, and never do anything else? */
#include <stdio.h>
#include <stdlib.h>
#include "hw.h"
#include "chip.h"

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("chip: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint32_t rows[67], config, control, address, now, done_at;
static bool dead;

uint32_t now_us(void) { return now++; }
void wait_us(uint32_t us) { now += us + 1; }
void fw_log(const char *fmt, ...) { (void)fmt; }
uint32_t reg_read(uint32_t r)
{
    bool done = !dead && config == 2 && control == 1 && now >= done_at;
    switch (r) {
    case 0x7E20F010: return done;
    case 0x7E20F018: return done ? rows[address] : 0xBAD;
    case 0x7E20F008: return control;
    case 0x7E20F01C: return address;
    }
    CHECK(!"a register that it has no need of");
    return 0;
}
void reg_write(uint32_t r, uint32_t v)
{
    switch (r) {
    case 0x7E20F004: CHECK(v == 0 || v == 2 || v == 3); config = v; return;
    case 0x7E20F008:                        /* anything but a read could be for ever */
        CHECK(v <= 1);
        if (v && !control)
            done_at = now + 5;
        control = v;
        return;
    case 0x7E20F00C: case 0x7E20F018: CHECK(v == 0); return;
    case 0x7E20F01C: CHECK(v < 67 && !control); address = v; return;
    }
    CHECK(!"a register that it has no need of");
}

int main(void)
{
    uint32_t why[CHIP_FAULT];
    rows[28] = 0x12345678;
    rows[29] = ~0x12345678u;
    rows[30] = 0x900092;
    rows[33] = 4;
    for (unsigned i = 0; i < 8; i++)
        rows[36 + i] = 100 + i;
    CHECK(chip_serial() == 0x12345678 && !config && !control);
    CHECK(!chip_fault(why));
    CHECK(chip_revision() == 0x900092 && chip_revision_more() == 4);
    for (unsigned i = 0; i < 8; i++)
        CHECK(chip_customer_otp(i) == 100 + i);
    CHECK(!chip_customer_otp(8));
    rows[29] ^= 0x10;                       /* the two copies don't agree */
    CHECK(!chip_serial() && chip_fault(why) && why[1] == 1 && why[2] == 0x10 && why[3] == 0x900092);
    dead = true;
    CHECK(!chip_serial() && chip_fault(why) && !why[1] && !config && !control);
    printf("chip: %u things right\n", checks);
    return 0;
}
