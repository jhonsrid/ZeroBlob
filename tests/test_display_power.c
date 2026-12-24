// SPDX-License-Identifier: GPL-2.0-only
/*
 * src/vpu/power.c's 3D core and src/clocks.c's pixel clock, on a model of their registers that's
 * from what Linux's bcm2835-power.c and clk-bcm2835.c expect. It can't show that the chip agrees.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "hw.h"
#include "../src/vpu/power.c"
#undef PASSWORD
#undef CM_GATE
#undef CM_ENABLE
#undef CM_BUSY
#include "../src/clocks.c"

uint32_t core_hz = 250000000, core_pll_hz = 1000000000;

#define CHECK(x) do { checks++; if (!(x)) { printf("display power: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static unsigned checks, opened;
static uint32_t regs[0x4000];               /* 0x7E100000 on */
static uint32_t asb[2] = { 3, 3 };          /* stopped */
static bool stuck;

void fw_log(const char *fmt, ...) { (void)fmt; }
uint32_t now_us(void) { static uint32_t t; return t++; }
void wait_us(uint32_t us) { (void)us; }

static uint32_t *at(uint32_t r)
{
    if (r >= ASB_V3D_SLAVE && r <= ASB_V3D_MASTER)
        return &asb[(r - ASB_V3D_SLAVE) / 4];
    CHECK(r >= 0x7E100000 && r < 0x7E104000);
    return &regs[(r - 0x7E100000) / 4];
}
uint32_t reg_read(uint32_t r) { return *at(r); }
void reg_write(uint32_t r, uint32_t v)
{
    CHECK(v >> 24 == 0x5A);                 /* or the chip ignores it */
    v &= 0xFFFFFF;
    uint32_t *p = at(r), was = *p;
    if (r == PM_GRAFX) {
        v &= ~(PM_UP_OK | PM_REPAIRED);
        v |= (v & PM_UP ? PM_UP_OK : 0) | (v & PM_REPAIR_MEMORY ? PM_REPAIRED : 0);
    } else if (r == CM_V3DCTL) {
        if (was & CM_BUSY)                  /* the source can't change while it runs */
            CHECK((v & 0xF) == (was & 0xF));
        v = (v & ~CM_BUSY) | (v & CM_ENABLE ? CM_BUSY : 0);
    } else if (r == CM_V3DDIV) {
        CHECK(!(*at(CM_V3DCTL) & CM_BUSY));
    } else if (r == ASB_V3D_SLAVE || r == ASB_V3D_MASTER) {
        CHECK(*at(CM_V3DCTL) & CM_BUSY && *at(PM_GRAFX) & V3D_RUN && *at(PM_GRAFX) & PM_CONNECT);
        bool stop = v & ASB_STOP;
        v = (v & ~ASB_STOPPED) | (stop && !stuck ? ASB_STOPPED : 0);
        opened += !stop;
    } else if (r == CM_PLLH) {
        *at(CM_LOCK) = v & CM_PLL_ANARST ? 0 : CM_LOCK_PLLH;
    }
    *p = v;
    if (asb[0] != 3 || asb[1] != 3)         /* never pull either out from under the bridges */
        CHECK(*at(CM_V3DCTL) & CM_BUSY && *at(PM_GRAFX) & V3D_RUN);
}

static void pixel(uint32_t hz)
{
    CHECK(pixel_clock_on(hz));
    uint64_t multiplier = (uint64_t)(*at(A2W_PLLH_CTRL) & 0xFF) << 20 | *at(A2W_PLLH_FRAC);
    uint64_t vco = multiplier * XOSC_HZ >> 20;
    uint32_t divider = *at(A2W_PLLH_PIX) & 0xFF;
    CHECK(vco + 100 >= VCO_MIN_HZ && vco <= VCO_MAX_HZ && divider);
    uint32_t got = (uint32_t)(vco / divider / 10);
    CHECK(got <= hz && got + 10 >= hz);
    CHECK(!(*at(A2W_PLLH_PIX) & PLL_CHANNEL_DISABLE) && *at(A2W_PLLH_CTRL) & PLL_CTRL_PRSTN);
    CHECK(*at(A2W_PLLH_DIG0 + 12) == DIG3_START && *at(A2W_PLLH_DIG0 + 8) == DIG2_START);
}

int main(void)
{
    *at(A2W_PLLH_DIG0 + 8) = DIG2_START;
    for (int i = 0; i < 5; i++) {
        CHECK(v3d_power(true) && v3d_powered() && asb[0] == 0 && asb[1] == 0);
        CHECK(*at(CM_V3DDIV) == 4u << 12 && (*at(CM_V3DCTL) & 0xF) == CM_SRC_PLLC_CORE0);
        CHECK(v3d_power(true) && opened == (unsigned)(i + 1) * 2);
        CHECK(v3d_power(false) && !v3d_powered() && !(*at(PM_GRAFX) & V3D_RUN) && *at(PM_GRAFX) & PM_UP_OK);
        CHECK(!(*at(CM_V3DCTL) & CM_BUSY));
    }
    CHECK(v3d_power(true));
    stuck = true;                           /* it won't let go: leave it running */
    CHECK(!v3d_power(false) && v3d_powered());
    static const uint32_t rates[] = { 25175000, 25200000, 27000000, 40000000, 65000000, 74250000, 85500000,
                                      108000000, 119000000, 146250000, 148351648, 148500000, 154000000, PIXEL_MAX_HZ };
    for (unsigned i = 0; i < sizeof rates / 4; i++)
        pixel(rates[i]);
    CHECK(!pixel_clock_on(0) && !pixel_clock_on(180000000));
    printf("display power: %u things right\n", checks);
    return 0;
}
