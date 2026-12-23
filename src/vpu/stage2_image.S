// SPDX-License-Identifier: GPL-2.0-only
/* The second stage, carried inside the first. */
.section .rodata
.balign 4
.globl stage2_start
.globl stage2_end
stage2_start:
    .incbin "build/stage2.bin"
.balign 4
stage2_end:
