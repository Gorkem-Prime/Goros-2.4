/* GOROS 2.4 - PVH (x86/HVM direct boot) 32 -> 64 bit gecis katmani */

.section .text
.code32

.global pvh_entry32
.type pvh_entry32, @function

pvh_entry32:
    cli
    cld

    movl %ebx, pvh_start_info

    movl %cr4, %eax
    orl $0x620, %eax
    movl %eax, %cr4

    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    movl $pvh_pml4, %eax
    movl %eax, %cr3

    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0

    lgdt pvh_gdtr
    ljmpl $0x08, $pvh_long64

.size pvh_entry32, . - pvh_entry32

.code64
pvh_long64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    jmp _start

.section .rodata
.align 8

pvh_gdtr:
    .word pvh_gdt_end - pvh_gdt - 1
    .long pvh_gdt

.align 8
pvh_gdt:
    .quad 0x0000000000000000
    .quad 0x00209A0000000000
    .quad 0x0000920000000000
pvh_gdt_end:

.section .bss
.align 4
pvh_start_info:
    .space 4

.section .data
.align 4096
pvh_pml4:
    .quad pvh_pdpt + 0x07             /* present | writable | user */
    .zero 4088

.align 4096
pvh_pdpt:
    .quad 0x0000000000000087          /* 0 - 1 GiB, 1 GiB page, user */
    .quad 0x0000004000000083          /* 1 - 2 GiB */
    .quad 0x0000008000000083          /* 2 - 3 GiB */
    .quad 0x000000C00000009B          /* 3 - 4 GiB, UC (MMIO/VGA) */
    .zero 4064

.section .note.xen,"a",@note
.align 4
    .long 4
    .long 4
    .long 18
    .asciz "Xen"
    .align 4
    .long pvh_entry32

.section .note.GNU-stack,"",@progbits