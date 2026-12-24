// SPDX-License-Identifier: GPL-2.0-only
.section .rodata
.balign 4
.globl test_program
.globl test_program_end
test_program:
    .incbin "build/speedtest-arm.bin"
.balign 4
test_program_end:
