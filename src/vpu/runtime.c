// SPDX-License-Identifier: GPL-2.0-only
/* What both stages need around their C code. See start.S. */
#include "hw.h"
#include "led.h"
#include "runtime.h"

#define L2_ALIAS            0x7EE01080
#define L2_ALIAS_ID         0x7EE01084
#define L2_ALIAS_ADDRESS    0x7EE01088

unsigned progress;

/* GCC makes calls to these. */
void *memset(void *to, int c, unsigned long n)
{
    for (volatile uint8_t *p = to; n--; p++)
        *p = (uint8_t)c;
    return to;
}

void *memcpy(void *restrict to, const void *restrict from, unsigned long n)
{
    volatile uint8_t *t = to;
    const uint8_t *f = from;
    if (!(((uintptr_t)t | (uintptr_t)f) & 3))
        for (; n >= 4; n -= 4, t += 4, f += 4)
            *(volatile uint32_t *)t = *(const uint32_t *)f;
    while (n--)
        *t++ = *f++;
    return to;
}

/* regs: r0 to r5, lr, then what the processor pushed. */
void exception_c(const uint32_t *regs, uint32_t number)
{
    static const char *const names[] = {
        "zero", "misaligned", "division by zero", "undefined instruction",
        "forbidden instruction", "illegal memory", "bus error", "floating point", "ISP",
        "dummy", "instruction cache", "vector core", "bad L2 alias", "breakpoint", "interrupt",
    };
    fw_log("\nException %u, %s\n", (unsigned)number, names[number]);
    for (int i = 0; i < 9; i++)
        fw_log("  %s %08x\n", i < 6 ? "r0-r5" : i == 6 ? "lr" : "pushed", (unsigned)regs[i]);
    fail_at(FAIL_EXCEPTION, number / 4 + 1, number % 4 + 1);
}

/* "Bad L2 alias": something in the L2 was used through a different view of the RAM from the one
 * that put it there. Broadcom's firmware clears this and carries on, so it does no harm. */
void alias_c(void)
{
    static unsigned count;
    if (count++ < 4)
        fw_log("L2 alias: %08x, by %08x\n", (unsigned)reg_read(L2_ALIAS_ADDRESS),
               (unsigned)reg_read(L2_ALIAS_ID));
    reg_write(L2_ALIAS, 0);
}

void start_c(uint32_t version)
{
    extern uint32_t _bss_start[], _bss_end[];
    for (volatile uint32_t *p = _bss_start; p < _bss_end; p++)
        *p = 0;
    stage_main(version);
}
