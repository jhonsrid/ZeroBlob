// SPDX-License-Identifier: GPL-2.0-only
/* Register access, and timing. */
#ifndef HW_H
#define HW_H

#include <stdbool.h>
#include <stdint.h>

static inline void hw_barrier(void) { __asm__ volatile("" ::: "memory"); }

static inline uint32_t reg_read(uint32_t bus)
{
    hw_barrier();
    uint32_t v = *(volatile uint32_t *)(uintptr_t)bus;
    hw_barrier();
    return v;
}

static inline void reg_write(uint32_t bus, uint32_t v)
{
    hw_barrier();
    *(volatile uint32_t *)(uintptr_t)bus = v;
    hw_barrier();
}

static inline void reg_set(uint32_t bus, uint32_t bits) { reg_write(bus, reg_read(bus) | bits); }
static inline void reg_clear(uint32_t bus, uint32_t bits) { reg_write(bus, reg_read(bus) & ~bits); }

/* The system timer: microseconds, wrapping after 71 minutes. */
static inline uint32_t now_us(void) { return reg_read(0x7E003004); }

static inline void wait_us(uint32_t us)
{
    uint32_t start = now_us();
    while (now_us() - start <= us)      /* <=: the first microsecond may be nearly over */
        ;
}

/* Wait until (register & mask) == want. False if it takes longer than timeout_us. */
static inline bool reg_wait(uint32_t bus, uint32_t mask, uint32_t want, uint32_t timeout_us)
{
    uint32_t start = now_us();
    while ((reg_read(bus) & mask) != want)
        if (now_us() - start > timeout_us)
            return (reg_read(bus) & mask) == want;
    return true;
}

/* Provided by whatever this is built into. */
void fw_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
