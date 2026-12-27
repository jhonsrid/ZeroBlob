// SPDX-License-Identifier: GPL-2.0-only
/*
 * The regulator's register is in Broadcom's cpr_apb2wtap.h, and what's known of its values in
 * docs/power-management.txt, both in https://github.com/librerpi/rpi-open-firmware. The rest is from a
 * plain Zero with Broadcom's firmware: with the ARM at 1 GHz and the core at 400 MHz, this register
 * had 5, and the firmware said 1.35 V.
 */
#include "speed.h"
#include "arm.h"
#include "config.h"
#include "core.h"
#include "hw.h"
#include "temperature.h"

#define PASSWORD            0x5A000000u
#define A2W_SMPS_A_VOLTS    0x7E1022A0      /* 5 bits, signed: steps of 25 mV */
#define   VOLTS_MASK            0x1Fu
/* Part of the same regulator, or of one beside it: nothing says what the bits do. These are what Broadcom's
 * firmware has. With what's there from power on (0x600 and 0x400), the ARM stops above about 950 MHz, whatever
 * the voltage; and so it does under Broadcom's firmware, if they're changed back. */
#define A2W_SMPS_CTLC0      0x7E1020C0      /* and 1 to 3 after it */
/* What to add to it for the steps above 1.2 V that over_voltage counts in. */
#define TO_OVER_VOLTAGE     1
/* Never more than this, whatever config.txt says: it's what Broadcom's firmware uses on a Zero. More
 * would wear the chip out sooner (theirs notes it for ever in the chip if you ask for more). */
#define MOST_OVER_VOLTAGE   6

#define MHZ                 1000000u
#define MOST_ARM_MHZ        1000
/* Without arm_freq and core_freq in config.txt: the same as Broadcom's on a Zero. */
#define USUAL_ARM_MHZ       1000
#define USUAL_CORE_MHZ      400
#define LEAST_ARM_MHZ       300             /* the PLL can't go slower */
#define HOT_ARM_HZ          (ARM_START_HZ / 2)

#define CAPPED_NOW      (1u << 1)
#define THROTTLED_NOW   (1u << 2)
#define CAPPED_EVER     (1u << 17)
#define THROTTLED_EVER  (1u << 18)

static uint32_t least = ARM_START_HZ, most = ARM_START_HZ, wanted = ARM_START_HZ;
static int32_t volts_low, volts_high;       /* as in the register */
static uint32_t turbo_start, turbo_us;      /* while turbo_us isn't 0, it's at full speed */
static uint32_t hot = 85000;
static enum { COOL, WARM, HOT } heat;       /* as asked; no more than the least; and half speed */
static uint32_t ever;

/* --- the voltage --- */

static int32_t volts(void)
{
    uint32_t v = reg_read(A2W_SMPS_A_VOLTS) & VOLTS_MASK;
    return v & 0x10 ? (int32_t)v - 32 : (int32_t)v;
}

/* Before the voltage goes up, with the ARM off: changing this under load stops it. From 3 down to 0, as for the
 * PLLs' groups. False if they don't take it. */
static bool prepare_regulator(void)
{
    static const uint32_t c[4] = { 0, 0, 0x610, 0x40 };
    for (uint32_t i = 4; i--; )
        reg_write(A2W_SMPS_CTLC0 + i * 4, PASSWORD | c[i]);
    wait_us(2000);
    for (uint32_t i = 0; i < 4; i++)
        if ((reg_read(A2W_SMPS_CTLC0 + i * 4) & 0xFFFFFF) != c[i]) {
            fw_log("speed: the regulator's settings didn't change\n");
            return false;
        }
    return true;
}

/* Only while the ARM is off, to be careful: one thing fewer that changes under it. One step at a time. False if the register doesn't take it. */
static bool set_volts(int32_t to)
{
    for (int32_t at = volts(); at != to; ) {
        at += at < to ? 1 : -1;
        reg_write(A2W_SMPS_A_VOLTS, PASSWORD | ((uint32_t)at & VOLTS_MASK));
        wait_us(1000);
        if (volts() != at) {
            fw_log("speed: the voltage is stuck at %d, not %d\n", (int)volts(), (int)at);
            return false;
        }
    }
    return true;
}

static uint32_t microvolts(int32_t v) { return (uint32_t)(1200000 + (v + TO_OVER_VOLTAGE) * 25000); }
uint32_t voltage_now(void) { return microvolts(volts()); }
uint32_t voltage_least(void) { return microvolts(volts_low); }
uint32_t voltage_most(void) { return microvolts(volts_high); }

/* --- the speed --- */

static void apply(void)
{
    uint32_t hz = turbo_us ? most : wanted;
    if (heat == WARM && hz > least)
        hz = least;
    if (heat == HOT && hz > HOT_ARM_HZ)
        hz = HOT_ARM_HZ;
    if (hz != arm_hz())
        arm_speed(hz);
}

static int32_t limit(int32_t v, int32_t low, int32_t high) { return v < low ? low : v > high ? high : v; }

/* An option in MHz; what we can't do is logged, not silently changed. */
static uint32_t mhz_option(const char *name, int32_t otherwise, int32_t low, int32_t high)
{
    int32_t asked = config_number(name, otherwise), v = limit(asked, low, high);
    if (v != asked && config_text(name))
        fw_log("speed: %s=%d isn't possible, so %d\n", name, (int)asked, (int)v);
    return (uint32_t)v * MHZ;
}

void speed_init(void)
{
    most = mhz_option("arm_freq", USUAL_ARM_MHZ, LEAST_ARM_MHZ, MOST_ARM_MHZ);
    int32_t least_mhz = (int32_t)(most / MHZ);
    if (least_mhz > (int32_t)(ARM_START_HZ / MHZ))
        least_mhz = ARM_START_HZ / MHZ;
    least = mhz_option("arm_freq_min", least_mhz, LEAST_ARM_MHZ, (int32_t)(most / MHZ));
    if (config_number("force_turbo", 0))
        least = most;
    wanted = least;
    turbo_us = (uint32_t)limit(config_number("initial_turbo", 60), 0, 60) * 1000000;
    hot = (uint32_t)limit(config_number("temp_limit", 85), 60, 85) * 1000;

    int32_t over = config_number("over_voltage", MOST_OVER_VOLTAGE);
    if (over > MOST_OVER_VOLTAGE)
        fw_log("speed: over_voltage=%d is too much, so %d\n", (int)over, MOST_OVER_VOLTAGE);
    over = limit(over, -16, MOST_OVER_VOLTAGE);
    volts_low = volts();
    volts_high = over - TO_OVER_VOLTAGE;
    if (volts_high < volts_low)             /* never less than we've been running with */
        volts_high = volts_low;

    uint32_t core = mhz_option("core_freq", USUAL_CORE_MHZ, CORE_START_HZ / MHZ, CORE_MOST_HZ / MHZ);
    /* What it starts with is enough for 700 and 250 MHz. For more, it's raised now and stays there. */
    if (most > ARM_START_HZ || core != CORE_START_HZ) {
        if (!prepare_regulator() || !set_volts(volts_high)) {
            core = CORE_START_HZ;
            most = most < ARM_START_HZ ? most : ARM_START_HZ;
            least = least < most ? least : most;
            wanted = least;
        }
        volts_low = volts();
    }
    /* It's at full speed before the OS starts, so that nothing changes under that at first. */
    arm_allow(most, turbo_us && most > ARM_START_HZ ? most : ARM_START_HZ);
    if (core != CORE_START_HZ)
        core_speed(core);
    fw_log("speed: ARM %u to %u MHz, core %u; voltage %d to %d, now %d\n", (unsigned)(least / MHZ),
           (unsigned)(most / MHZ), (unsigned)(core_hz / MHZ), (int)volts_low, (int)volts_high, (int)volts());
}

void speed_start(void)
{
    turbo_start = now_us();
    apply();
}

void speed_request(uint32_t hz)
{
    turbo_us = 0;
    wanted = hz < least ? least : hz > most ? most : hz;
    apply();
}

uint32_t speed_least(void) { return least; }
uint32_t speed_most(void) { return most; }
bool speed_is_turbo(void) { return arm_hz() > least; }

/* --- the temperature --- */

/* Down to the least 5 degrees below the limit, and to half speed at it; and back when it's 5 degrees
 * cooler than that. */
static void check_heat(void)
{
    uint32_t t;
    if (!temperature(&t))                   /* if the sensor stops answering, stay as we are */
        return;
    int was = heat;
    if (t >= hot)
        heat = HOT;
    else if (t >= hot - 5000)
        heat = heat == HOT ? HOT : WARM;
    else if (t > hot - 10000)
        heat = heat == COOL ? COOL : WARM;
    else
        heat = COOL;
    if (heat != (unsigned)was)
        fw_log("speed: %u thousandths of a degree, heat %d\n", (unsigned)t, (int)heat);
    ever |= heat == HOT ? THROTTLED_EVER | CAPPED_EVER : heat == WARM ? CAPPED_EVER : 0;
}

void speed_check(void)
{
    static uint32_t last;
    if (now_us() - last < 1000000)
        return;
    last = now_us();
    if (turbo_us && last - turbo_start >= turbo_us)
        turbo_us = 0;
    check_heat();
    apply();
}

uint32_t speed_hot(void) { return hot; }

uint32_t speed_flags(void)
{
    return ever | (heat == HOT ? THROTTLED_NOW | CAPPED_NOW : heat == WARM ? CAPPED_NOW : 0);
}
