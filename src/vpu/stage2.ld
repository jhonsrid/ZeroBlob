/* The second stage: in the last 256 KB of RAM, uncached (as Broadcom's start.elf is). The
 * address is STAGE2_ADDRESS in sdram.h, and the size STAGE2_SPACE. */
ENTRY(_start)
MEMORY { ram (rwx) : ORIGIN = 0xDFFC0000, LENGTH = 256K }
SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > ram
    .text 0xDFFC0200 : { KEEP(*(.text.start)) *(.text .text.*) } > ram
    .rodata : { *(.rodata .rodata.*) } > ram
    .data : { *(.data .data.*) . = ALIGN(4); } > ram
    .bss (NOLOAD) : { . = ALIGN(4); _bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(4); _bss_end = .; } > ram
    _exception_stack_top = ORIGIN(ram) + LENGTH(ram) - 16;
    _stack_top = _exception_stack_top - 4K;
    /DISCARD/ : { *(.eh_frame*) *(.comment) }
}
ASSERT(SIZEOF(.vectors) == 0x200, "the exception table must fill the space before _start")
ASSERT(_bss_end + 64K <= _stack_top, "no room for the stack")
