.section .bss
.align 8
syscall_kernel_rsp:
    .quad 0
syscall_user_rsp:
    .quad 0

.section .text

.extern syscall_dispatch

/* SYSCALL / SYSRET kurulumu: rdi = giris adresi, rsi = cekirdek yigini */
.global syscall_init_asm
.type syscall_init_asm, @function

syscall_init_asm:
    movq %rsi, syscall_kernel_rsp(%rip)

    /* LSTAR = syscall giris adresi */
    movq %rdi, %rax
    movq %rdi, %rdx
    shrq $32, %rdx
    movl $0xC0000082, %ecx
    wrmsr

    /* STAR: kernel CS = 0x08, user taban = 0x10 (SS=0x18, CS=0x20) */
    movl $0xC0000081, %ecx
    xorl %eax, %eax
    movl $0x00100008, %edx
    wrmsr

    /* EFER.SCE = 1 */
    movl $0xC0000080, %ecx
    rdmsr
    orl $1, %eax
    wrmsr

    /* FMASK: SYSCALL sirasinda IF temizlenir */
    movl $0xC0000084, %ecx
    movl $0x200, %eax
    xorl %edx, %edx
    wrmsr

    ret

.size syscall_init_asm, . - syscall_init_asm

/* Cekirdek syscall yigini ayari: rdi = yigin tepe adresi */
.global syscall_set_kernel_stack
.type syscall_set_kernel_stack, @function

syscall_set_kernel_stack:
    movq %rdi, syscall_kernel_rsp(%rip)
    ret

.size syscall_set_kernel_stack, . - syscall_set_kernel_stack

/* SYSCALL giris noktasi */
.global syscall_entry
.type syscall_entry, @function

syscall_entry:
    swapgs
    movq %rsp, syscall_user_rsp(%rip)
    movq syscall_kernel_rsp(%rip), %rsp

    pushq syscall_user_rsp(%rip)
    pushq %rcx
    pushq %r11
    pushq %r9
    pushq %r8
    pushq %r10
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rax

    movq %rsp, %rdi
    cld
    call syscall_dispatch

    addq $8, %rsp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %r10
    popq %r8
    popq %r9
    popq %r11
    popq %rcx
    popq %rsp

    swapgs
    sysretq

.size syscall_entry, . - syscall_entry

.section .note.GNU-stack,"",@progbits
