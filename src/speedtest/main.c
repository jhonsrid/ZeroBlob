// SPDX-License-Identifier: GPL-2.0-only
/*
 * In place of stage2.c, in build/speedtest.bin: what makes drawing slow? The ARM draws as RPIZeroMonitor's demo
 * does, with one thing changed at a time. The results are on the screen, as there may be no serial port. It needs nothing from the SD card
 * and never starts an OS. What it does to the chip is within what Broadcom's firmware does.
 */
#include <stdarg.h>
#include "../vpu/arm.c"
#include "core.h"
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
    volatile uint16_t *fb = (volatile uint16_t *)(uintptr_t)surface.address;
    for (uint32_t y = 0; y < 16 * SCALE; y++)
        for (uint32_t x = 0; x < 8 * SCALE; x++) {
            bool on = font[c - 32][y / SCALE] >> (7 - x / SCALE) & 1;
            fb[(line * 16 * SCALE + y) * surface.pitch / 2 + column * 8 * SCALE + x] = on ? 0xFFFF : 0x0008;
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

static bool drawing;
static void load_program(void)
{
    extern const uint32_t test_program[], test_program_end[];
    volatile uint32_t *to = RAM_POINTER(arm_ram, boot.kernel);
    for (uint32_t i = 0; i < (uint32_t)(test_program_end - test_program); i++)
        to[i] = test_program[i];
    for (uint32_t i = 0; i < SHARED_WORDS; i++)
        shared()[i] = 0;
    /* It draws after what the screen shows. */
    shared()[SHARED_PITCH] = surface.pitch;
    shared()[SHARED_PAGE] = drawing ? (surface.address & 0x3FFFFFFF) + surface.pitch * surface.height : 0;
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

/* --- what may make a difference --- */

/* 1: wait for the ARM's next request as mailbox.c does: this reads the same register all the time, and its
 * instructions come from the RAM, past the caches. */
#define FROM_ARM_STATUS 0x7E00B9B8
#define   EMPTY             (1u << 30)
static void __attribute__((noinline)) wait_from_ram(uint32_t us) { reg_wait(FROM_ARM_STATUS, EMPTY, 0, us); }

/* 2: exactly the same, but from a copy of its instructions that's only ever run through the caches. */
#define COPY_WORDS      64u
static uint32_t copy[COPY_WORDS] __attribute__((aligned(256)));
static void copy_wait(void)
{
    const uint8_t *from = (const uint8_t *)(uintptr_t)wait_from_ram;
    volatile uint8_t *to = (volatile uint8_t *)copy;
    for (uint32_t i = 0; i < sizeof copy; i++)
        to[i] = from[i];
    (void)to[sizeof copy - 1];
}
static void wait_from_cache(uint32_t us)
{
    ((void (*)(uint32_t))((uintptr_t)copy & 0x1FFFFFFF))(us);
}

/* 3: does the L2 cache read the rest of a line from the RAM when part of it is written? */
#define L2_CONTROL      0x7EE01000
#define   L2_NO_WRITE_ALLOCATE  (1u << 1)

struct way {
    const char *name;
    bool from_cache, no_allocate;
    uint32_t responses;
};

/* Draw for 2 seconds. */
static void try(const struct way *w)
{
    say("%s", w->name);
    column = 38;
    stop_arm();
    write_responses = w->responses;
    (w->no_allocate ? reg_set : reg_clear)(L2_CONTROL, L2_NO_WRITE_ALLOCATE);
    drawing = true;
    if (!start_again() || !in_program()) {
        say("didn't start: step %u, fault %u\n", (unsigned)shared()[SHARED_STEP],
            (unsigned)shared()[SHARED_FAULT]);
        return;
    }
    (w->from_cache ? wait_from_cache : wait_from_ram)(2000000);
    uint32_t frames = shared()[SHARED_FRAMES], map = shared()[SHARED_MAP_US];
    uint32_t sprites = shared()[SHARED_SPRITES_US], wrong = shared()[SHARED_WRONG];
    if (!frames || !sprites) {
        say("drew nothing: step %u, fault %u\n", (unsigned)shared()[SHARED_STEP], (unsigned)shared()[SHARED_FAULT]);
        return;
    }
    map /= frames;
    sprites /= frames;
    uint32_t left = map < 16000 ? 16000 - map : 0;      /* about 0.7 ms of a frame is for other things */
    say("map %u us, %u sprites %u us: about %u at 60 fps%s\n", (unsigned)map, SPRITES, (unsigned)sprites,
        (unsigned)(left * SPRITES / sprites), wrong ? ", WRONG ANSWERS" : "");
}

static const struct way as_it_is = { "As it is", false, false, 0 };
static const struct way all = { "2, 4 and 5 together", true, true, C0_BRESP2 };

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
    /* As RPIZeroMonitor has it, so that the scaler uses as much memory as it does there. */
    const struct screen_wants wants = { .most_khz = 162000, .width = DRAW_WIDTH, .height = DRAW_HEIGHT };
    screen_want(&wants);
    if (!screen_for_linux(false, 16, &surface) || surface.width != DRAW_WIDTH || surface.height != DRAW_HEIGHT)
        fail(FAIL_SCREEN);
    copy_wait();

    say("RPIZeroFirmware speed test 9: drawing. This takes about a minute.\n\n");
    load_program();
    enum arm_result r = arm_start();
    if (r != ARM_OK || !in_program()) {
        say("arm_start: %u, power %u\n", (unsigned)r, arm_power_problem);
        finished("It didn't start.");
    }
    in_the_program = true;
    say("ARM %u MHz measured, core %u MHz. Control %x, L2 %x, priorities", (unsigned)(arm_measured_hz / MHZ),
        (unsigned)(core_hz / MHZ), (unsigned)reg_read(ARM_CONTROL0), (unsigned)reg_read(L2_CONTROL));
    for (uint32_t at = 0x7E009000; at <= 0x7E009020; at += 4)
        say(" %u", (unsigned)reg_read(at));
    say("\nArbiters");
    for (uint32_t at = 0x7E009040; at <= 0x7E00905C; at += 4)
        say(" %x", (unsigned)reg_read(at));
    say("\n\n");

    static const struct way ways[] = {
        { "2 GPU waits from its cache", true, false, 0 },
        { "3 Write responses 1", false, false, C0_BRESP_MASK & ~C0_BRESP2 },
        { "4 Write responses 2", false, false, C0_BRESP2 },
        { "5 L2 doesn't allocate for writes", false, true, 0 },
    };
    try(&as_it_is);
    for (unsigned i = 0; i < sizeof ways / sizeof ways[0]; i++)
        try(&ways[i]);
    try(&all);
    try(&as_it_is);

    say("\nIf the screen goes black in 15 seconds, that's the core at 400 MHz: photograph it now.\n");
    wait_us(15000000);
    stop_arm();
    set_volts(VOLTS_AT_1GHZ);
    say("Core %s\n", core_speed(400 * MHZ) ? "at 400 MHz" : "wouldn't change");
    try(&as_it_is);
    try(&all);
    stop_arm();
    core_speed(CORE_START_HZ);
    finished("Finished.");
}
