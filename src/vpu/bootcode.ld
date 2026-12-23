/* See start.S. Everything, stack included, must fit in the L2 cache. */
ENTRY(_start)
MEMORY { cache (rwx) : ORIGIN = 0x80000000, LENGTH = 128K }
SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > cache
    .text 0x80000200 : { KEEP(*(.text.start)) *(.text .text.*) } > cache
    .rodata : { *(.rodata .rodata.*) } > cache
    .data : { *(.data .data.*) . = ALIGN(4); } > cache
    _image_end = .;
    .bss (NOLOAD) : { . = ALIGN(4); _bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(4); _bss_end = .; } > cache
    _exception_stack_top = ORIGIN(cache) + LENGTH(cache) - 16;
    _stack_top = _exception_stack_top - 2K;
    /DISCARD/ : { *(.eh_frame*) *(.comment) }
}
ASSERT(SIZEOF(.vectors) == 0x200, "the exception table must fill the space before _start")
ASSERT(_bss_end + 16K <= _stack_top, "no room for the stack")
