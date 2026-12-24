// SPDX-License-Identifier: GPL-2.0-only
/*
 * In place of stage2.c, in build/speedtest.bin: which of the ways of changing the ARM's speed and voltage
 * work? The results are on the screen, as there may be no serial port. It needs nothing from the SD card
 * and never starts an OS. What it does to the chip is within what Broadcom's firmware does.
 */
#include <stdarg.h>
#include "../vpu/arm.c"
#include "font.h"
#include "ramtest.h"
#include "runtime.h"
#include "scaler.h"
#include "screen.h"
#include "shared.h"
#include "temperature.h"
#undef SHARED

#define MHZ             1000000u
#define VOLTS_REG       0x7E1022A0
#define VOLTS_AT_1GHZ   5               /* see speed.c */

struct boot boot;

/* --- the screen --- */

static struct surface surface;
static uint32_t line, column;
#define SCALE   (surface.width >= 1600 ? 2u : 1u)

static void put(char c)
{
    if (c == '\n' || (column + 1) * 8 * SCALE > surface.width) {
        line++;
        column = 0;
        if (c == '\n')
            return;
    }
    if (c < 32 || c > 126 || (line + 1) * 16 * SCALE > surface.height)
        return;
    volatile uint32_t *fb = (volatile uint32_t *)(uintptr_t)surface.address;
    for (uint32_t y = 0; y < 16 * SCALE; y++)
        for (uint32_t x = 0; x < 8 * SCALE; x++) {
            bool on = font[c - 32][y / SCALE] >> (7 - x / SCALE) & 1;
            fb[(line * 16 * SCALE + y) * surface.pitch / 4 + column * 8 * SCALE + x] = on ? 0xFFFFFF : 0x000040;
        }
    column++;
}

static void number(uint32_t v, unsigned base, unsigned width)
{
    char digits[12];
    unsigned n = 0;
    do
        digits[n++] = "0123456789abcdef"[v % base];
    while (v /= base);
    while (n < width)
        digits[n++] = '0';
    while (n)
        put(digits[--n]);
}

/* %s, %u, %d and %x (always 6 digits). */
static void say(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    for (; *f; f++) {
        if (*f != '%') {
            put(*f);
            continue;
        }
        f++;
        if (*f == 's') {
            for (const char *s = va_arg(a, const char *); *s; s++)
                put(*s);
        } else if (*f == 'x') {
            number(va_arg(a, unsigned), 16, 6);
        } else {
            int v = va_arg(a, int);
            if (*f == 'd' && v < 0) {
                put('-');
                v = -v;
            }
            number((uint32_t)v, 10, 1);
        }
    }
    va_end(a);
}

/* --- the voltage --- */

static int32_t volts(void)
{
    uint32_t v = reg_read(VOLTS_REG) & 0x1F;
    return v & 0x10 ? (int32_t)v - 32 : (int32_t)v;
}

static void set_volts(int32_t to)
{
    for (int32_t at = volts(), i = 0; at != to && i < 32; at = volts(), i++) {
        set(VOLTS_REG, (uint32_t)(at < to ? at + 1 : at - 1) & 0x1F);
        wait_us(1000);
    }
}

/* --- the ARM --- */

static volatile uint32_t *shared(void) { return RAM_POINTER(arm_ram, SHARED_ADDRESS); }

static void load_program(void)
{
    extern const uint32_t test_program[], test_program_end[];
    volatile uint32_t *to = RAM_POINTER(arm_ram, boot.kernel);
    for (uint32_t i = 0; i < (uint32_t)(test_program_end - test_program); i++)
        to[i] = test_program[i];
    for (uint32_t i = 0; i < SHARED_WORDS; i++)
        shared()[i] = 0;
}

/* It's been told to go to our own program: does it get there, and once round it? */
static bool in_program(void)
{
    uint32_t start = now_us();
    while (!shared()[SHARED_LOOPS])
        if (now_us() - start > 500000)
            return false;
    return true;
}

static bool in_the_program;

/* Exceptions go to the program's own code for them. */
static void catch_faults(void)
{
    volatile uint32_t *vectors = RAM_POINTER(arm_ram, 0);
    uint32_t faults = RAM_POINTER(arm_ram, boot.kernel)[1];
    for (uint32_t i = 0; i < 8; i++) {
        vectors[i] = 0xE59FF018;                        /* ldr pc, 8 words on */
        vectors[8 + i] = faults + i * 8;
    }
    RAM_POINTER(arm_ram, MARKER)[0] = 0;                /* to see if it starts all over again */
}


/* Hold it in reset, wherever it is. If it's working, it's asked to stop using the bus first. */
static void stop_arm(void)
{
    uint32_t start = now_us();
    shared()[SHARED_STOP] = 1;
    while (in_the_program && !shared()[SHARED_STOPPED] && now_us() - start < 500000)
        ;
    in_the_program = false;
    wait_us(1000);
    hold_in_reset();
}

/* Let it run the start code: does floating point work? With gated, its clock is stopped as its reset ends, so
 * that all of it sees that at the same time. */
static bool start_code(bool gated)
{
    stop_arm();
    if (gated) {
        reg_clear(ARM_CONTROL0, C0_BOOT_HIGH);
        set(CM_ARMCTL, ARMCTL_PLLB);
        wait_us(10);
        set(PM_PROC, value(PM_PROC) | PM_ARM_RUN);
        wait_us(10);
        set(CM_ARMCTL, ARMCTL_PLLB | ARMCTL_ENABLE);
        wait_us(10);
    }
    if (!run() || !marked(1))
        return false;
    read_speed();
    return float_works();
}

/* As the firmware does it, and on to the program. */
static bool start_again(void)
{
    stop_arm();
    load_program();
    if (!run() || !run_until_float_works())
        return false;
    wait_us(1000);                          /* it has left the first page by now */
    catch_faults();
    go_to_kernel();
    in_the_program = true;
    return true;
}

/* Does it carry on, with the right answers? */
static bool works(uint32_t ms)
{
    uint32_t loops = shared()[SHARED_LOOPS], start = now_us(), moved = start;
    while (now_us() - start < ms * 1000) {
        uint32_t n = shared()[SHARED_LOOPS];
        if (n != loops) {
            loops = n;
            moved = now_us();
        }
        if (shared()[SHARED_WRONG] || now_us() - moved > 500000)
            return false;
    }
    return true;
}

static bool report(bool ok)
{
    if (ok)
        say("OK, %u MHz measured, %u loops\n", (unsigned)(shared()[SHARED_KHZ] + 500) / 1000,
            (unsigned)shared()[SHARED_LOOPS]);
    else if (shared()[SHARED_WRONG])
        say("WRONG ANSWERS: %u in %u loops\n", (unsigned)shared()[SHARED_WRONG], (unsigned)shared()[SHARED_LOOPS]);
    else
        say("STOPPED after %u loops\n", (unsigned)shared()[SHARED_LOOPS]);
    return ok;
}

static void __attribute__((noreturn)) finished(const char *why)
{
    uint32_t t = 0;
    temperature(&t);
    say("\n%s %u degrees. PLLB %x %x, lock %x, volts %d.\nPlease photograph this screen.\n", why,
        (unsigned)t / 1000, (unsigned)value(A2W_PLLB_CTRL), (unsigned)value(A2W_PLLB_FRAC),
        (unsigned)value(CM_LOCK), (int)volts());
    for (bool on = true;; on = !on) {
        led(on);
        wait_us(1000000);
    }
}

static void count_float(const char *name, bool gated)
{
    uint32_t bad = 0;
    say("  %s: ", name);
    for (int i = 0; i < 500; i++)
        bad += !start_code(gated);
    say("bad after %u of 500 resets\n", (unsigned)bad);
}

void stage_main(uint32_t version)
{
    (void)version;
    if (!cache_flush())
        fail(FAIL_CACHE);
    boot.arm_size = boot.gpu_start = 496u << 20;
    boot.kernel = KERNEL_ADDRESS;
    unsigned power = peripherals_power_on();
    if (power)
        fail_at(FAIL_SCREEN, SCREEN_NO_POWER, power);
    enum screen_problem problem = screen_on(true);
    if (problem)
        fail_at(FAIL_SCREEN, problem, 0);
    if (!screen_for_linux(false, 32, &surface) || surface.depth != 32)
        fail(FAIL_SCREEN);

    say("RPIZeroFirmware speed test 8. This takes about 2 minutes.\n\n");

    say("Starting: ");
    arm_allow(1000 * MHZ, ARM_START_HZ);
    load_program();
    enum arm_result r = arm_start();
    if (r != ARM_OK)
        say("(arm_start: %u, power %u) ", (unsigned)r, arm_power_problem);
    if (!report(r == ARM_OK && in_program() && works(1000)))
        finished("It doesn't even do that.");

    in_the_program = true;
    stop_arm();
    set_volts(VOLTS_AT_1GHZ);
    arm_speed(1000 * MHZ);

    say("\nFloating point, at 1000 MHz:\n");
    count_float("as it was", false);
    count_float("with its clock stopped as the reset ends", true);
    count_float("as it was, again", false);

    say("\nStarting the program 500 times, with another reset when it's bad:\n");
    uint32_t good = 0, more = 0, most = 0;
    for (int i = 0; i < 500; i++) {
        bool ok = start_again();
        more += resets;
        most = resets > most ? resets : most;
        if (ok && in_program() && works(30))
            good++;
        else
            say("  stopped at step %u, fault %u at %x, %u wrong\n", (unsigned)shared()[SHARED_STEP],
                (unsigned)shared()[SHARED_FAULT], (unsigned)shared()[SHARED_PC], (unsigned)shared()[SHARED_WRONG]);
    }
    say("  %u of 500 worked, with %u more resets, at most %u for one start\n", (unsigned)good, (unsigned)more,
        (unsigned)most);
    finished("Finished.");
}
