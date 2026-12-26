.section .text.start
.global _start
.type _start, @function
.extern main

_start:
    xorq %rbp, %rbp
    call main

    /* main() donus degerini (eax/rdi) kullanarak SYS_EXIT (int 0x80) cagir */
    movslq %eax, %rdi
    xorq %rax, %rax       /* SYS_EXIT = 0 */
    int $0x80

.hang:
    jmp .hang
.size _start, . - _start

.section .note.GNU-stack,"",@progbits
