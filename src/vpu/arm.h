// SPDX-License-Identifier: GPL-2.0-or-later
/* Starting the ARM. */
#ifndef ARM_H
#define ARM_H

#include <stdbool.h>
#include <stdint.h>

/* Without a config.txt. The rest is ours: 3.75 MB for the framebuffer, enough for the two pages of
 * 1280x720 that are the most RPIZeroMonitor asks for (3.52 MB), and 256 KB for this firmware. The OS
 * maps whole MBs. See boot.arm_size and boot.gpu_start for what it really is. */
#define ARM_RAM_DEFAULT (508u << 20)
#define ARM_START_HZ    700000000u          /* see speed.h for the rest */
#define KERNEL_ADDRESS  0x8000u             /* unless config.txt says otherwise */

/* RAM as the ARM sees it: through the L2 cache, which it shares with the GPU's DMA. The OS
 * counts on this: it adds this to addresses that it gives to the GPU or DMA. */
#define ARM_RAM         0x40000000u

/* The one in use: RAM_UNCACHED if the ARM wouldn't start with ARM_RAM. */
extern uint32_t arm_ram;

enum arm_result {
    ARM_OK,
    ARM_NO_CLOCK = 1,
    ARM_NO_POWER = 2,           /* and it never ran. See arm_power_problem */
    ARM_NEVER_RAN = 3,
    ARM_NO_PERIPHERALS = 4,     /* it runs, but its first use of them didn't finish */
    ARM_NO_KERNEL = 5,          /* it works, but the OS didn't turn on the LED */
    ARM_NO_REQUEST = 6,         /* the OS did, but its first request never came */
};
/* What to run is in `boot`, and already in RAM. */
enum arm_result arm_start(void);
/* Change its speed: 300 MHz to 1 GHz. It carries on running meanwhile. Use speed.h for this: more
 * than ARM_START_HZ needs more voltage. */
void arm_speed(uint32_t hz);
/* Before it starts: the most that it will be asked for, and how fast to be when it does start. */
void arm_allow(uint32_t most, uint32_t first);
uint32_t arm_hz(void);

extern uint32_t arm_measured_hz;        /* by the ARM as it starts, for ARM_START_HZ; 0 if it didn't say */
extern unsigned arm_power_problem;      /* what power_domain_on returned */

#endif
