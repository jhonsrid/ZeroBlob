// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>
#include "uart.h"
#include "hw.h"

#define GPFSEL1         0x7E200004
#define CM_UARTCTL      0x7E1010F0
#define CM_UARTDIV      0x7E1010F4
#define   CM_PASSWORD       0x5A000000u
#define   CM_SRC_CRYSTAL    1u
#define   CM_ENABLE         (1u << 4)
#define   CM_BUSY           (1u << 7)
#define UART            0x7E201000
#define UART_DR         (UART + 0x00)
#define UART_FR         (UART + 0x18)
#define   FR_TX_FULL        (1u << 5)
#define UART_IBRD       (UART + 0x24)
#define UART_FBRD       (UART + 0x28)
#define UART_LCRH       (UART + 0x2C)
#define   LCRH_8BIT_FIFO    0x70u
#define UART_CR         (UART + 0x30)
#define   CR_ENABLE_TX      0x101u
#define UART_ICR        (UART + 0x44)

void uart_init(void)
{
    reg_write(UART_CR, 0);

    reg_write(CM_UARTCTL, CM_PASSWORD | CM_SRC_CRYSTAL);
    reg_wait(CM_UARTCTL, CM_BUSY, 0, 1000);
    reg_write(CM_UARTDIV, CM_PASSWORD | 1u << 12);                  /* 19.2 MHz */
    reg_write(CM_UARTCTL, CM_PASSWORD | CM_SRC_CRYSTAL | CM_ENABLE);

    /* 19.2 MHz / 16 / 115200 = 10 + 27/64 */
    reg_write(UART_ICR, 0x7FF);
    reg_write(UART_IBRD, 10);
    reg_write(UART_FBRD, 27);
    reg_write(UART_LCRH, LCRH_8BIT_FIFO);
    reg_write(UART_CR, CR_ENABLE_TX);

    reg_write(GPFSEL1, (reg_read(GPFSEL1) & ~(7u << 12)) | 4u << 12);   /* GPIO 14: ALT0 */
}

static bool quiet;
void uart_log(bool on) { quiet = !on; }

/* Through the same view of the RAM as the ARM's (ARM_RAM), so that Linux sees it as it's written. */
#ifndef LOG_MEMORY
#define LOG_MEMORY ((volatile struct kept_log *)(uintptr_t)(0x40000000u | LOG_ADDRESS))
#endif
static bool keeping, line_started;

static void keep(char c)
{
    volatile struct kept_log *log = LOG_MEMORY;
    log->text[log->written % sizeof log->text] = c;
    log->written++;
}

static void keep_digits(uint32_t v, unsigned width, char pad)
{
    char digits[10];
    for (unsigned i = 0; i < width; i++, v /= 10)
        digits[i] = v || !i ? (char)('0' + v % 10) : pad;
    while (width)
        keep(digits[--width]);
}

static void keep_char(char c)
{
    if (!line_started) {                    /* when, in seconds */
        uint32_t ms = now_us() / 1000;
        keep('[');
        keep_digits(ms / 1000, 5, ' ');
        keep('.');
        keep_digits(ms % 1000, 3, '0');
        keep(']');
        keep(' ');
    }
    keep(c);
    line_started = c != '\n';
}

void keep_log(void)
{
    LOG_MEMORY->written = 0;
    LOG_MEMORY->magic = LOG_MAGIC;
    keeping = true;
}

static void send(char c);
static void put_char(char c)
{
    if (keeping)
        keep_char(c);
    if (!quiet)
        send(c);
}

static void send(char c)
{
    if (c == '\n')
        send('\r');
    if (reg_wait(UART_FR, FR_TX_FULL, 0, 10000))
        reg_write(UART_DR, (uint8_t)c);
}

static void put_number(uint32_t v, unsigned base, unsigned width, char pad, bool negative)
{
    char digits[12];
    unsigned n = 0;
    do {
        digits[n++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v);
    if (negative)
        digits[n++] = '-';
    for (unsigned i = n; i < width; i++)
        put_char(pad);
    while (n)
        put_char(digits[--n]);
}

void fw_log(const char *fmt, ...)
{
    if (quiet && !keeping)
        return;
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put_char(*fmt);
            continue;
        }
        char pad = ' ';
        unsigned width = 0;
        if (*++fmt == '0')
            pad = *fmt++;
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (unsigned)(*fmt++ - '0');
        switch (*fmt) {
        case 'c':
            put_char((char)va_arg(ap, int));
            break;
        case 's':
            for (const char *s = va_arg(ap, const char *); *s; s++)
                put_char(*s);
            break;
        case 'd': {
            int v = va_arg(ap, int);
            put_number(v < 0 ? -(uint32_t)v : (uint32_t)v, 10, width, pad, v < 0);
            break;
        }
        case 'u':
            put_number(va_arg(ap, unsigned), 10, width, pad, false);
            break;
        case 'x':
            put_number(va_arg(ap, unsigned), 16, width, pad, false);
            break;
        case 0:
            fmt--;
            break;
        default:
            put_char(*fmt);
        }
    }
    va_end(ap);
}
