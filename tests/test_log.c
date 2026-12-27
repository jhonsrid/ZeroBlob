// SPDX-License-Identifier: GPL-2.0-only
/* src/vpu/uart.c: the log that's kept in RAM. Writes one to the file named, for test_log.py to read. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static uint32_t ram[(32 << 10) / 4 + 4];
#define LOG_MEMORY ((volatile struct kept_log *)(void *)ram)
#include "../src/vpu/uart.c"

static uint32_t now, sent;
uint32_t now_us(void) { return now; }
void wait_us(uint32_t us) { now += us; }
uint32_t reg_read(uint32_t r) { (void)r; return 0; }
void reg_write(uint32_t r, uint32_t v) { (void)v; sent += r == UART_DR; }

int main(int argc, char **argv)
{
    fw_log("before\n");                     /* not kept yet, but sent */
    if (argc < 2 || ram[0] || sent != 8)
        return 1;
    uart_log(false);
    sent = 0;
    keep_log();
    ram[LOG_SPACE / 4] = 0x5A5A5A5A;
    unsigned lines = (unsigned)atoi(argv[2]);
    for (unsigned i = 0; i < lines; i++) {
        now = i * 1001;
        fw_log("line %u, %s", i, "in ");
        fw_log("two parts %08x\n", i);
    }
    if (sent || ram[LOG_SPACE / 4] != 0x5A5A5A5A) {
        printf("log: sent %u, or too long\n", (unsigned)sent);
        return 1;
    }
    FILE *f = fopen(argv[1], "wb");
    return !f || fwrite(ram, LOG_SPACE, 1, f) != 1 || fclose(f);
}
