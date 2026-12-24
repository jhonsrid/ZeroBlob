// SPDX-License-Identifier: GPL-2.0-only
/* The speed test's right answer is right: the same work, done here. */
#include <stdint.h>
#include <stdio.h>
#include "../src/speedtest/shared.h"
static uint32_t memory[64u * 1024];
#define WORK memory
#include "../src/speedtest/work.h"

int main(void)
{
    uint32_t got = work();
    if (got != RIGHT_ANSWER || work() != got) {
        printf("speedtest: the answer is 0x%08X\n", got);
        return 1;
    }
    printf("speedtest: right answer\n");
    return 0;
}
