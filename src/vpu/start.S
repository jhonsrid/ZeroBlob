// SPDX-License-Identifier: GPL-2.0-only
/*
 * Where each stage of our firmware starts. For the first, the boot ROM loads bootcode.bin at
 * 0x80000000 and jumps to 0x80000200. RAM isn't working yet: this is the GPU's 128 KB L2 cache,
 * which nothing gets evicted from as long as we stay within it. The second stage has the same
 * layout, elsewhere.
 *
 * On an exception the processor switches to the stack in r28, pushes pc and sr, and jumps to
 * an address from the table (which must be 512-aligned; so it goes in the first 512 bytes).
 */
.section .vectors, "a"
vectors:
    .long exc0, exc1, exc2, exc3, exc4, exc5, exc6, exc7
    .long exc8, exc9, exc10, exc11, exc12, exc13
    .rept 114
    .long exc14                 // software and hardware interrupts: we use none
    .endr

.section .text.start, "ax"
.globl _start
_start:
    di
    version r0
    btest r0, 16                // the second processor, if it ever gets here
    bne park
    mov sp, _stack_top
    mov r28, _exception_stack_top
    mov r1, vectors
    mov r2, 0x7e002030          // the interrupt controllers' table address
    st r1, (r2)
    mov r2, 0x7e002830
    st r1, (r2)
    bl start_c
park:
    sleep
    b park

.text
.macro exception n
exc\n:
    stm lr, (--sp)
    stm r0-r5, (--sp)
    mov r1, \n
    b exception_common
.endm
    exception 0
    exception 1
    exception 2
    exception 3
    exception 4
    exception 5
    exception 6
    exception 7
    exception 8
    exception 9
    exception 10
    exception 11
exc12:                          // an L2 alias: note it and carry on
    stm lr, (--sp)
    stm r0-r5, (--sp)
    stm r6-r15, (--sp)
    stm r16-r23, (--sp)
    bl alias_c
    ldm r16-r23, (sp++)
    ldm r6-r15, (sp++)
    ldm r0-r5, (sp++)
    ld lr, (sp++)
    rti
    exception 13
    exception 14
exception_common:
    mov r0, sp
    bl exception_c              // doesn't return
    b park
