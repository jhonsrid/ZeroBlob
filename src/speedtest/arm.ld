/* The ARM's part of the speed test. The rest of its memory is in arm_main.c. */
ENTRY(_start)
SECTIONS
{
    . = 0x8000;
    .text : { KEEP(*(.text.start)) *(.text .text.* .rodata .rodata.*) }
    .data : { *(.data .data.*) . = ALIGN(4); }
    .bss : { *(.bss .bss.* COMMON) . = ALIGN(4); }
    /DISCARD/ : { *(.comment) *(.ARM.*) }
}
ASSERT(SIZEOF(.data) + SIZEOF(.bss) == 0, "it's only copied, not started properly, so it can't have any")
