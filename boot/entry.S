
.section .text
.global _start
.type _start, @function

.extern kernel_main

_start:
    cli

    # Kernel stack hazırlığı
    lea kernel_stack_top(%rip), %rsp
    andq $-16, %rsp

    # Direction flag temizle
    cld

    # Kernel başlangıcına geç
    call kernel_main

    # Kernel geri dönerse işlemciyi durdur
.halt:
    cli
    hlt
    jmp .halt


.section .bss
.align 16

kernel_stack_bottom:
    .skip 65536

kernel_stack_top:

.section .note.GNU-stack,"",@progbits
