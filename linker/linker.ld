/* GOROS 2.4 Bağlayıcı Betiği (x86_64, PVH / QEMU -kernel uyumlu) */

ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)

KERNEL_VIRTUAL_BASE = 0x0000000000100000;
KERNEL_HIGH_BSS     = 0x0000000004000000;

SECTIONS
{
    . = KERNEL_VIRTUAL_BASE;

    __kernel_start = .;

    .text : ALIGN(0x1000)
    {
        *(.text.boot)
        *(.text .text.*)
    }

    .note.xen : ALIGN(4)
    {
        *(.note.xen)
    }

    .rodata : ALIGN(0x1000)
    {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(0x1000)
    {
        *(.data .data.*)
    }

    /* ISA DMA (SB16) buffer must stay below 16 MiB and below userspace (0x400000). */
    .bss.low_dma : ALIGN(0x1000)
    {
        __bss_start = .;
        *(.bss.low_dma)
    }

    /* Reserve 0x00400000..0x04000000 (60 MiB) strictly for userspace ELF programs. */
    . = KERNEL_HIGH_BSS;

    .bss : ALIGN(0x1000)
    {
        *(COMMON)
        *(.bss .bss.*)
        __bss_end = .;
    }

    __kernel_end = .;

    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.comment)
        *(.note.GNU-stack)
    }
}
