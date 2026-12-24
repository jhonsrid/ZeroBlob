// SPDX-License-Identifier: GPL-2.0-only
/* The registers are in "BCM2835 ARM Peripherals", chapter 6. */
#include "gpio.h"
#include "config.h"
#include "hw.h"

#define GPFSEL0         0x7E200000
#define GPSET0          0x7E20001C
#define GPCLR0          0x7E200028
#define GPLEV0          0x7E200034
#define GPPUD           0x7E200094
#define GPPUDCLK0       0x7E200098

void gpio_function(uint32_t pin, enum gpio_function f)
{
    uint32_t reg = GPFSEL0 + pin / 10 * 4, shift = pin % 10 * 3;
    reg_write(reg, (reg_read(reg) & ~(7u << shift)) | (uint32_t)f << shift);
}

bool gpio_level(uint32_t pin) { return reg_read(GPLEV0 + pin / 32 * 4) >> pin % 32 & 1; }

static bool next_is(const char **text, char a, char b)
{
    if ((*text)[0] != a || (*text)[1] != b || ((*text)[2] && (*text)[2] != ','))
        return false;
    *text += 2;
    return true;
}

bool gpio_option(const char *text)
{
    uint32_t pins[2] = { 0, 0 };
    do {
        int32_t first, last;
        if (!config_parse_number(&text, &first))
            return false;
        last = first;
        if (*text == '-' && (text++, !config_parse_number(&text, &last)))
            return false;
        if (first < 0 || last < first || last >= (int32_t)GPIO_PINS)
            return false;
        for (int32_t p = first; p <= last; p++)
            pins[p / 32] |= 1u << p % 32;
    } while (*text == ',' && text++);
    if (*text++ != '=')
        return false;

    static const uint8_t alternates[] = { GPIO_ALT0, GPIO_ALT1, GPIO_ALT2, GPIO_ALT3, GPIO_ALT4,
                                          GPIO_ALT5 };
    int function = -1, level = -1, pull = -1;
    do {
        if (next_is(&text, 'i', 'p'))
            function = GPIO_INPUT;
        else if (next_is(&text, 'o', 'p'))
            function = GPIO_OUTPUT;
        else if (next_is(&text, 'd', 'h'))
            level = 1;
        else if (next_is(&text, 'd', 'l'))
            level = 0;
        else if (next_is(&text, 'p', 'u'))
            pull = 2;
        else if (next_is(&text, 'p', 'd'))
            pull = 1;
        else if (next_is(&text, 'p', 'n') || next_is(&text, 'n', 'p'))
            pull = 0;
        else {
            int n = text[0] == 'a' ? text[1] - '0' : -1;
            if (n < 0 || n > 5 || !next_is(&text, 'a', (char)('0' + n)))
                return false;
            function = alternates[n];
        }
    } while (*text == ',' && text++);

    /* The level first, so that a new output doesn't start with the wrong one. */
    for (uint32_t bank = 0; bank < 2; bank++)
        if (level >= 0 && pins[bank])
            reg_write((level ? GPSET0 : GPCLR0) + bank * 4, pins[bank]);
    for (uint32_t p = 0; p < GPIO_PINS && function >= 0; p++)
        if (pins[p / 32] >> p % 32 & 1)
            gpio_function(p, (enum gpio_function)function);
    if (pull >= 0) {
        reg_write(GPPUD, (uint32_t)pull);
        wait_us(5);
        reg_write(GPPUDCLK0, pins[0]);
        reg_write(GPPUDCLK0 + 4, pins[1]);
        wait_us(5);
        reg_write(GPPUD, 0);
        reg_write(GPPUDCLK0, 0);
        reg_write(GPPUDCLK0 + 4, 0);
    }
    return true;
}
