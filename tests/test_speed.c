// SPDX-License-Identifier: GPL-2.0-only
/*
 * src/vpu/speed.c, arm.c and core.c changing speeds, on a model of the PLLs and the regulator. At every
 * register write: is there enough voltage for how fast everything is, and never too much? It can't
 * show that the chip agrees.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hw.h"
#include "arm.h"
#include "boot.h"
#include "config.h"
#include "core.h"
#include "speed.h"

#define VOLTS       0x7E1022A0
#define PLLB_CTRL   0x7E1021E0
#define PLLB_FRAC   0x7E1022E0
#define PLLB_ANA1   0x7E1020F4
#define PLLC_CTRL   0x7E102120
#define PLLC_FRAC   0x7E102220
#define VPUCTL      0x7E101008
#define VPUDIV      0x7E10100C
#define LOCK        0x7E101114

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("speed: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint32_t regs[0x4000], clock_us, degrees = 40000;
static bool sensor = true, stuck_volts, pllc_broken, arm_on;
static int32_t volts_start, volts_top;
static char log_text[4000];

/* What arm.c needs for starting the ARM, which this doesn't do. */
struct boot boot;
void led(bool on) { (void)on; }
bool cache_flush(void) { return true; }
uint32_t chip_serial(void) { return 0; }
uint32_t chip_revision(void) { return 0; }
unsigned power_domain_on(uint32_t r, uint32_t running) { (void)r; (void)running; return 0; }

bool temperature(uint32_t *t) { *t = degrees; return sensor; }
uint32_t now_us(void) { return clock_us++; }
void wait_us(uint32_t us) { clock_us += us; }
void fw_log(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    size_t n = strlen(log_text);
    vsnprintf(log_text + n, sizeof log_text - n, fmt, a);
    va_end(a);
}

static uint32_t *at(uint32_t r)
{
    CHECK(r >= 0x7E100000 && r < 0x7E104000);
    return &regs[(r - 0x7E100000) / 4];
}
static int32_t volts_are(void) { int32_t v = (int32_t)*at(VOLTS); return v > 15 ? v - 32 : v; }
/* With the prescaler, and divided by 2. */
static double pll(uint32_t ctrl, uint32_t frac) { return ((*at(ctrl) & 0x3FF) + *at(frac) / 1048576.0) * 19.2; }
static double arm_mhz(void) { return pll(PLLB_CTRL, PLLB_FRAC) / (*at(PLLB_ANA1) & 1u << 14 ? 1 : 2); }
static double core_mhz(void)
{
    return (*at(VPUCTL) & 0xF) == 1 ? 19.2 : pll(PLLC_CTRL, PLLC_FRAC) / (*at(VPUDIV) >> 12);
}

uint32_t reg_read(uint32_t r)
{
    if (r == LOCK)
        return pllc_broken && (*at(PLLC_CTRL) & 0x3FF) != 52 ? 0 : 1u << 10 | 1u << 9;
    return *at(r);
}
void reg_write(uint32_t r, uint32_t v)
{
    CHECK(v >> 24 == 0x5A);
    v &= 0xFFFFFF;
    uint32_t was = *at(r);
    int32_t volts_were = volts_are();
    CHECK(r != VOLTS || !arm_on);           /* see set_volts */
    if (r == VOLTS && stuck_volts)
        return;
    if (r == PLLB_CTRL)                     /* one step at a time, and nothing else in it changes */
        CHECK((v & ~0x3FFu) == (was & ~0x3FFu) && abs((int)(v & 0x3FF) - (int)(was & 0x3FF)) <= 1);
    if (r == PLLC_CTRL || r == PLLC_FRAC || r == VPUDIV)
        CHECK((*at(VPUCTL) & 0xF) == 1);    /* the core isn't using it */
    *at(r) = v;
    if (r == VOLTS)
        CHECK(!(v & ~0x1Fu) && abs(volts_are() - volts_were) == 1);
    CHECK(volts_are() >= volts_start && volts_are() <= volts_top);
    CHECK(arm_mhz() < 1000.001 && core_mhz() < 400.001);
    if (arm_mhz() > 700.001 || core_mhz() > 250.001)
        CHECK(volts_are() == volts_top);
}

/* What stage2.c does, with this config.txt. */
static void start(const char *config, int32_t volts, int32_t top)
{
    static const struct config_board board = { .type = 9 };
    if (arm_hz() != ARM_START_HZ)           /* undo the last test's */
        arm_speed(ARM_START_HZ);
    log_text[0] = 0;
    arm_on = false;
    memset(regs, 0, sizeof regs);
    volts_start = volts;
    volts_top = top;
    *at(VOLTS) = (uint32_t)volts & 0x1F;
    core_hz = CORE_START_HZ;
    core_pll_hz = 1000000000;
    *at(PLLC_CTRL) = 0x21034;               /* as in core_fast */
    *at(PLLC_FRAC) = 87380;
    *at(VPUCTL) = 0x45;
    *at(VPUDIV) = 4 << 12;
    degrees = 40000;
    config_parse(config, (uint32_t)strlen(config), &board);
    speed_init();
    bool prescaled = speed_most() > 875000000;
    *at(PLLB_CTRL) = prescaled ? 0x21024 : 0x21048;     /* and start_clock */
    *at(PLLB_FRAC) = prescaled ? 480597 : 961195;
    *at(PLLB_ANA1) = prescaled ? 0x144000 : 0x140000;
    CHECK(arm_mhz() > 699.99 && arm_mhz() < 700.01);
    arm_on = true;
    speed_start();
}
static void seconds(uint32_t n)
{
    while (n--) {
        clock_us += 1000001;
        speed_check();
    }
}
static bool runs(uint32_t mhz)
{
    double off = arm_mhz() - mhz;
    return arm_hz() == mhz * 1000000 && off < 0.01 && off > -0.01;
}

int main(void)
{
    start("arm_freq=700\ncore_freq=250", 0, 0);         /* the slowest: the voltage doesn't change */
    CHECK(core_hz == 250000000 && core_mhz() < 250.01);
    speed_request(1000000000);
    CHECK(runs(700) && speed_most() == 700000000 && voltage_most() == 1350000);
    degrees = 85000, seconds(1);
    CHECK(runs(350));
    degrees = 40000, seconds(1);
    CHECK(runs(700));
    start("arm_freq=850", 0, 5);            /* without the prescaler */
    CHECK(runs(850));
    seconds(61);
    CHECK(runs(700));
    start("", 0, 5);                        /* the usual speeds */
    CHECK(runs(1000) && speed_least() == 700000000 && speed_most() == 1000000000);
    CHECK(core_hz == 400000000 && core_mhz() > 399.99 && volts_are() == 5);
    seconds(61);
    CHECK(runs(700) && core_hz == 400000000 && volts_are() == 5);
    start("arm_freq=1000\ncore_freq=250", 0, 5);
    /* Exactly what Broadcom's firmware has in these at 1 GHz, but for the last bit of the fraction. */
    CHECK(runs(1000) && *at(PLLB_CTRL) == 0x21034 && *at(PLLB_FRAC) / 2 == 0x15556 / 2 - 1);
    CHECK(volts_are() == 5 && voltage_now() == 1350000 && voltage_most() == 1350000 && speed_is_turbo());
    CHECK(speed_least() == 700000000 && speed_most() == 1000000000 && core_hz == 250000000);
    seconds(58);
    CHECK(runs(1000));
    seconds(3);                             /* nobody asked for anything: initial_turbo is over */
    CHECK(runs(700) && volts_are() == 5 && !speed_is_turbo());
    /* What Linux's cpufreq does. */
    for (int i = 0; i < 2000; i++) {
        uint32_t mhz = 700 + 100 * ((uint32_t)rand() % 4);
        speed_request(mhz * 1000000);
        CHECK(runs(mhz) && volts_are() == 5);
    }
    speed_request(0);
    CHECK(runs(700));
    speed_request(~0u);
    CHECK(runs(1000));

    /* Heat. */
    CHECK(speed_hot() == 85000 && speed_flags() == 3u << 17);   /* it was hot before, above */
    degrees = 79999, seconds(1);
    CHECK(runs(1000) && speed_flags() == 3u << 17);
    degrees = 80000, seconds(1);
    CHECK(runs(700) && speed_flags() == (1u << 1 | 3u << 17));
    speed_request(900000000);               /* not now */
    CHECK(runs(700));
    degrees = 85000, seconds(1);
    CHECK(runs(350) && speed_flags() == (3u << 1 | 3u << 17) && volts_are() == 5);
    sensor = false, seconds(3), sensor = true;
    degrees = 80001, seconds(1);
    CHECK(runs(350));
    degrees = 79000, seconds(1);
    CHECK(runs(700));
    degrees = 75001, seconds(1);
    CHECK(runs(700));
    degrees = 75000, seconds(1);
    CHECK(runs(900) && speed_flags() == 3u << 17);

    /* The first request ends the turbo. */
    start("arm_freq=1000\ninitial_turbo=30", 0, 5);
    CHECK(runs(1000));
    speed_request(800000000);
    CHECK(runs(800));
    start("arm_freq=1000\ninitial_turbo=0", 0, 5);
    CHECK(runs(700));
    start("arm_freq=1000\nforce_turbo=1", 0, 5);
    seconds(100);
    speed_request(700000000);
    CHECK(runs(1000) && speed_least() == 1000000000);
    /* As it always was. */
    start("arm_freq=700\ncore_freq=250", 0, 0);
    speed_request(1000000000);
    CHECK(runs(700) && speed_most() == 700000000);
    start("arm_freq=1200\narm_freq_min=100\n", 0, 5);
    CHECK(runs(1000) && speed_least() == 300000000 && strstr(log_text, "arm_freq=1200 isn't possible"));
    speed_request(0);
    CHECK(runs(300));

    /* over_voltage: up to 6, and never less than it started with. */
    start("arm_freq=1000\nover_voltage=8", 0, 5);
    CHECK(volts_are() == 5 && strstr(log_text, "too much"));
    start("arm_freq=1000\nover_voltage=4", 0, 3);
    CHECK(volts_are() == 3 && voltage_now() == 1300000);
    start("over_voltage=-16", 0, 0);
    start("arm_freq=1000\nover_voltage=2147483647", -1, 5);
    seconds(70);
    CHECK(volts_are() == 5 && voltage_now() == 1350000);
    start("arm_freq=1000", 7, 7);                        /* more than ours already: leave it */
    CHECK(runs(1000));

    /* The core, which needs the voltage all the time. */
    start("core_freq=400", 0, 5);
    seconds(70);
    CHECK(runs(700) && volts_are() == 5 && core_hz == 400000000 && core_mhz() > 399.99);
    CHECK((*at(PLLC_CTRL) & 0x3FF) == 0x3E && *at(PLLC_FRAC) == 0x80000 && *at(VPUDIV) == 3 << 12);
    for (uint32_t mhz = 251; mhz <= 400; mhz++) {
        char text[40];
        snprintf(text, sizeof text, "core_freq=%u", mhz);
        start(text, 0, 5);
        CHECK(core_hz == mhz * 1000000 && core_mhz() > mhz - 0.01 && core_pll_hz <= 1200000000);
    }
    start("core_freq=500", 0, 5);
    CHECK(core_hz == 400000000);
    pllc_broken = true;
    start("core_freq=400", 0, 5);
    CHECK(core_hz == 250000000 && core_mhz() > 249.99 && core_mhz() < 250.01);
    pllc_broken = false;

    /* If the voltage won't change, nothing gets faster. */
    stuck_volts = true;
    start("arm_freq=1000\ncore_freq=400\nforce_turbo=1\n", 0, 0);
    CHECK(runs(700) && core_hz == 250000000 && speed_most() == 700000000 && speed_least() == 700000000);
    speed_request(1000000000);
    CHECK(runs(700));
    printf("speed: %u things right\n", checks);
    return 0;
}
