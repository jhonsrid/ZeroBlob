// SPDX-License-Identifier: GPL-2.0-only
/* In place of src/hw.h when testing on a computer: the registers are the test's own functions. */
#ifndef HW_H
#define HW_H

#include <stdbool.h>
#include <stdint.h>

uint32_t reg_read(uint32_t bus);
void reg_write(uint32_t bus, uint32_t v);
uint32_t now_us(void);
void wait_us(uint32_t us);
void fw_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static inline void reg_set(uint32_t bus, uint32_t bits) { reg_write(bus, reg_read(bus) | bits); }
static inline void reg_clear(uint32_t bus, uint32_t bits) { reg_write(bus, reg_read(bus) & ~bits); }
static inline bool reg_wait(uint32_t bus, uint32_t mask, uint32_t want, uint32_t timeout_us)
{
    uint32_t start = now_us();
    while ((reg_read(bus) & mask) != want)
        if (now_us() - start > timeout_us)
            return (reg_read(bus) & mask) == want;
    return true;
}

#endif
