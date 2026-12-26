ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)

USER_BASE = 0x0000000000400000;

SECTIONS
{
    . = USER_BASE;

    .text : ALIGN(0x1000)
    {
        *(.text.start)
        *(.text .text.*)
    }

    .rodata : ALIGN(0x1000)
    {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(0x1000)
    {
        *(.data .data.*)
    }

    .bss : ALIGN(0x1000)
    {
        *(COMMON)
        *(.bss .bss.*)
    }

    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.comment)
        *(.note.GNU-stack)
    }
}
