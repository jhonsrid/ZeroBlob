// SPDX-License-Identifier: GPL-2.0-only
/*
 * src/vpu/arm.c starting a real (well, QEMU's) ARM1176: this program is the VPU, and shares the
 * RAM with it through a file. The "kernel" is a few instructions that note what they were given.
 */
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include "hw.h"
#include "sdram.h"

static uint8_t *shared;
#define RAM_POINTER(view, address) ((void)(view), (volatile uint32_t *)(void *)(shared + (address)))
#include "../src/vpu/arm.c"

struct boot boot;
#define NOTES   0x100000u                   /* where the kernel writes */

void led(bool on) { (void)on; }
bool cache_flush(void) { return true; }
uint32_t chip_serial(void) { return 0x12345678; }
uint32_t chip_revision(void) { return 0x900093; }
unsigned power_domain_on(uint32_t reg, uint32_t running) { (void)reg; (void)running; return 0; }
uint32_t reg_read(uint32_t r) { return r == CM_LOCK ? LOCK_PLLB : r == ARM_ID ? ARM_ID_VALUE : 0; }
uint32_t now_us(void)
{
    struct timeval t;
    gettimeofday(&t, 0);
    return (uint32_t)t.tv_sec * 1000000u + (uint32_t)t.tv_usec;
}
void wait_us(uint32_t us) { (void)us; }

static pid_t qemu;
static unsigned bad_starts;                 /* say that floating point doesn't work, this many times */
static void stop(void);
static const char *file;
static char debugger[100];

/* The last thing that arm.c logs before it lets the ARM go to the kernel. QEMU remembers its
 * translation of the code at 0, and wouldn't notice that we change it, as a real ARM with its cache
 * off does. So stop it here, and see refresh(). */
void fw_log(const char *fmt, ...)
{
    if (strstr(fmt, "cycles in") && qemu)
        kill(qemu, SIGSTOP);
}
static void stop(void)
{
    if (qemu > 0) {
        kill(qemu, SIGKILL);
        waitpid(qemu, 0, 0);
    }
    qemu = 0;
}
static void failed(int s) { (void)s; stop(); _exit(1); }
/* The bridge is what lets it run, so that's when to start QEMU. */
void reg_write(uint32_t r, uint32_t v)
{
    static bool mapped;
    if (r == ARM_TRANSLATE)
        mapped = true;
    if (r != ARM_CONTROL1 || v & C1_BRIDGE_STOP || !mapped)
        return;
    mapped = false;
    stop();                                 /* a reset */
    qemu = fork();
    if (!qemu) {
        char backend[256], gdb[128];
        snprintf(gdb, sizeof gdb, "unix:%s,server=on,wait=off", debugger);
        snprintf(backend, sizeof backend, "memory-backend-file,id=ram,size=512M,share=on,mem-path=%s", file);
        execlp("qemu-system-arm", "qemu-system-arm", "-M", "raspi0,memory-backend=ram", "-object",
               backend, "-display", "none", "-serial", "none", "-monitor", "none",
               "-gdb", gdb, (char *)0);
        _exit(1);
    }
    /* arm.c only waits as long as a real one needs. */
    volatile uint32_t *cycles_done = RAM_POINTER(0, MARKER + 8);
    for (int i = 0; i < 1000 && !*cycles_done; i++)
        usleep(10000);
    usleep(10000);
    assert(*RAM_POINTER(0, MARKER + 16) == 1);
    if (bad_starts) {
        bad_starts--;
        *RAM_POINTER(0, MARKER + 16) = 2;
    }
}

/* One request to QEMU's debugger port, and its answer. */
static void ask(int s, const char *what)
{
    char text[1100], got = 0;
    uint8_t sum = 0;
    for (const char *p = what; *p; p++)
        sum += (uint8_t)*p;
    int n = snprintf(text, sizeof text, "$%s#%02x", what, sum);
    assert(write(s, text, (size_t)n) == n);
    while (got != '#')
        assert(read(s, &got, 1) == 1);
    assert(read(s, text, 2) == 2 && write(s, "+", 1) == 1);
}

/* Write the first page again, through QEMU, and start again from the last page. */
static void refresh(void)
{
    uint8_t page[PAGE];
    memcpy(page, shared, PAGE);
    kill(qemu, SIGCONT);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    strcpy(a.sun_path, debugger);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(s >= 0 && !connect(s, (struct sockaddr *)&a, sizeof a));     /* which stops the ARM */
    ask(s, "?");
    char text[600];
    for (uint32_t at = 0; at < PAGE; at += 256) {
        int n = snprintf(text, sizeof text, "M%x,100:", at);
        for (uint32_t i = 0; i < 256; i++)
            n += snprintf(text + n, sizeof text - (size_t)n, "%02x", page[at + i]);
        ask(s, text);
    }
    uint32_t pc = LAST_PAGE;
    snprintf(text, sizeof text, "Pf=%02x%02x%02x%02x", pc & 0xFF, pc >> 8 & 0xFF, pc >> 16 & 0xFF, pc >> 24);
    ask(s, text);
    ask(s, "D");
    close(s);
}

static const uint32_t kernel[] = {
    0xE3A04601,         /* mov r4, #0x100000 */
    0xE1A0500F,         /* mov r5, pc         (this + 8) */
    0xE584000C,         /* str r0, [r4, #12] */
    0xE5841004,         /* str r1, [r4, #4] */
    0xE5842008,         /* str r2, [r4, #8] */
    0xE5845010,         /* str r5, [r4, #16] */
    0xE3A06001,         /* mov r6, #1 */
    0xE5846000,         /* str r6, [r4] */
    0xEAFFFFFE,         /* b . */
};
/* As in raspberrypi/tools, armstubs/armstub.S, but it also notes that it ran. */
static const uint32_t stub[] = {
    0xE3A04601,         /* mov r4, #0x100000 */
    0xE3A05002,         /* mov r5, #2 */
    0xE5845014,         /* str r5, [r4, #20] */
    0xE59F20E4,         /* ldr r2, tags       (0xF8) */
    0xE59F30E4,         /* ldr r3, kernel     (0xFC) */
    0xE3A00000,         /* mov r0, #0 */
    0xE59F1000,         /* ldr r1, machine */
    0xE12FFF13,         /* bx r3 */
    0xC42,
};

static uint32_t tree;                       /* the next test's device tree */

static void test(const char *name, uint32_t at, bool with_stub, bool tags, const char *line)
{
    volatile uint32_t *notes = (volatile uint32_t *)(void *)(shared + NOTES);
    memset(shared, 0, 2u << 20);
    memset(&boot, 0, sizeof boot);
    boot.arm_size = 496u << 20;
    memset(shared + LAST_PAGE, 0, PAGE);
    boot.kernel = at;
    boot.kernel_size = 6000;
    boot.stub = with_stub;
    boot.tags = tags;
    boot.tree = tree;
    if (tree)                               /* then there are no tags, even if they're allowed */
        tags = false;
    strcpy(boot.command_line, line);
    if (*line) {
        boot.initrd = 0x1B000000;
        boot.initrd_size = 12345;
    }
    /* The rest of the kernel, to see that none of it is lost. */
    for (uint32_t i = 0; i < boot.kernel_size; i++)
        shared[at + i] = (uint8_t)(i * 7 + 1);
    memcpy(shared + at, kernel, sizeof kernel);
    if (with_stub) {
        memcpy(shared, stub, sizeof stub);
        *(uint32_t *)(void *)(shared + STUB_MAGIC_AT) = STUB_MAGIC;
        shared[3000] = 99;                     /* it's longer than where the tags usually are */
    }
    arm_measured_hz = 0;
    enum arm_result result = arm_start();
    refresh();
    for (int i = 0; i < 100 && !notes[0]; i++)
        usleep(20000);
    if (result != ARM_OK || !notes[0]) {
        printf("arm: %s: result %d, notes %08x\n", name, result, notes[0]);
        stop();
        exit(1);
    }
    assert(notes[3] == 0 && notes[1] == MACHINE && notes[4] == at + 12);
    assert(notes[5] == (with_stub ? 2 : 0));
    uint32_t t = notes[2];
    assert(t == (tree ? tree : !tags ? 0 : with_stub ? LAST_PAGE + LAST_PAGE_TAGS : TAGS));
    uint32_t tags_end = t;
    if (tags) {
        const uint32_t *w = (const uint32_t *)(const void *)(shared + t);
        uint32_t seen = 0;
        assert(w[0] == 2 && w[1] == 0x54410001);
        while (w[1]) {
            if (w[1] == 0x54410002)
                assert(w[2] == boot.arm_size && w[3] == 0), seen |= 1;
            if (w[1] == 0x54420005)
                assert(w[2] == boot.initrd && w[3] == boot.initrd_size), seen |= 2;
            if (w[1] == 0x54410009)
                assert(!strcmp((const char *)(w + 2), line)), seen |= 4;
            if (w[1] == 0x54410007)
                assert(w[2] == 0x900093), seen |= 8;
            w += w[0];
        }
        assert(seen == (*line ? 15u : 9u));
        tags_end = (uint32_t)((const uint8_t *)(w + 2) - shared);
    }
    for (uint32_t i = sizeof kernel; i < boot.kernel_size; i++)
        if (at + i < t || at + i >= tags_end)
            assert(shared[at + i] == (uint8_t)(i * 7 + 1));
    if (tree && !with_stub && at >= PAGE)
        assert(!*(uint32_t *)(void *)(shared + TAGS));
    if (with_stub)
        assert(shared[3000] == 99);
    printf("arm: %s: right\n", name);
    stop();
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    file = argv[1];
    snprintf(debugger, sizeof debugger, "/tmp/test_arm.%d", (int)getpid());
    int fd = open(file, O_RDWR | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0 && !ftruncate(fd, RAM_SIZE));
    shared = mmap(0, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(shared != MAP_FAILED);
    atexit(stop);
    signal(SIGABRT, failed);                /* assert: don't leave QEMU running */
    static char longest[COMMAND_LINE];
    memset(longest, 'x', sizeof longest - 1);
    test("as RPIZeroMonitor starts", 0x8000, false, true, "");
    test("command line and initrd", 0x8000, false, true, "console=tty1 root=/dev/mmcblk0p2");
    test("the longest command line", 0x8000, false, true, longest);
    test("no tags", 0x8000, false, false, "x");
    test("another address", 0x200000 + 0x8000, false, true, "x");
    test("kernel_old", 0, false, true, "x");
    test("kernel_old, no tags", 0, false, false, "");
    test("ARM stub", 0x8000, true, true, "x");
    bad_starts = 3;
    test("floating point bad 3 times", 0x8000, false, true, "x");
    assert(!bad_starts && resets == 3);
    tree = 0x1EFF0000;
    test("device tree", 0x8000, false, true, "x");
    test("device tree and kernel_old", 0, false, false, "x");
    test("device tree and ARM stub", 0x8000, true, true, "x");
    unlink(file);
    unlink(debugger);
    return 0;
}
