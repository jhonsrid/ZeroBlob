// SPDX-License-Identifier: GPL-2.0-only
/* The work whose answer is always RIGHT_ANSWER, in WORDS words at WORK. */
#define WORDS       (64u * 1024)            /* 256 KB: more than the ARM's caches, and the L2 */

static uint32_t work(void)
{
    uint32_t x = 0x12345678, sum = 0;
    for (uint32_t i = 0; i < WORDS; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        WORK[i] = x;
    }
    double d = 1.0;
    for (uint32_t i = 0; i < WORDS; i++) {
        sum = sum * 31 + (WORK[i] ^ WORK[(i * 97) % WORDS]);
        if (i % 16 == 0)
            d = d * 1.0000001 + (double)(sum & 0xFFFF) / 65537.0;
    }
    union { double d; uint32_t w[2]; } u = { d };
    return sum ^ u.w[0] ^ u.w[1];
}
