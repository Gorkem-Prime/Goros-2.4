
.section .text
.global goros_boot_prepare
.type goros_boot_prepare, @function

goros_boot_prepare:
    cli
    cld

    # x86_64 işlemci kontrolü
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx

    movl $0x80000000, %eax
    cpuid

    cmpl $0x80000001, %eax
    jb .unsupported

    movl $0x80000001, %eax
    cpuid

    # Long Mode desteği kontrolü
    testl $(1 << 29), %edx
    jz .unsupported

    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax

    # İşlemci hazır
    ret

.unsupported:
    # Desteklenmeyen işlemci
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax

    cli
1:
    hlt
    jmp 1b

.section .note.GNU-stack,"",@progbits
