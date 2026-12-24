// SPDX-License-Identifier: GPL-2.0-only
/* The second stage, carried inside the first. */
.section .rodata
.balign 4
.globl stage2_start
.globl stage2_end
stage2_start:
#ifndef STAGE2_IMAGE
#define STAGE2_IMAGE "build/stage2.bin"
#endif
    .incbin STAGE2_IMAGE
.balign 4
stage2_end:
