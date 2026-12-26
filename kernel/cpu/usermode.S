/* GOROS 2.4 - Ring 3 (User Mode) Gecisleri ve int 0x80 ISR Stub
 *
 * GDT sirasi (GOROS 2.4 kernel/cpu/gdt.c ile birebir uyumlu):
 *   0x08 = Kernel Code (DPL 0)
 *   0x10 = Kernel Data (DPL 0)
 *   0x18 = User Data   (DPL 3 -> selector 0x1B)
 *   0x20 = User Code   (DPL 3 -> selector 0x23)
 *   0x28 = TSS
 */

.section .bss
.align 8
.global user_return_rsp
user_return_rsp:
    .quad 0
.global user_return_rip
user_return_rip:
    .quad 0
.global user_exit_code_slot
user_exit_code_slot:
    .quad 0

.section .text

.extern syscall_int80_dispatch
.extern syscall_dispatch

/* void enter_ring3(uint64_t entry, uint64_t user_rsp, uint64_t argc, uint64_t argv)
 *   rdi = entry RIP
 *   rsi = user RSP
 *   rdx = argc
 *   rcx = argv
 */
.global enter_ring3
.type enter_ring3, @function
enter_ring3:
    cli

    /* Kullanici veri segmentlerini yukle (GDT_USER_DATA | 3 = 0x1B) */
    movw $0x1B, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs

    /* iretq cercevesi: SS, RSP, RFLAGS, CS, RIP */
    pushq $0x1B          /* User SS (DPL=3) */
    pushq %rsi           /* User RSP */
    pushfq
    popq %rax
    orq $0x200, %rax     /* IF=1: kesmeler kullanici alaninda acik */
    pushq %rax           /* RFLAGS */
    pushq $0x23          /* User CS (GDT_USER_CODE | 3 = 0x23) */
    pushq %rdi           /* User RIP */

    /* Kullanici main(argc, argv) argumanlari */
    movq %rdx, %rdi
    movq %rcx, %rsi
    xorq %rax, %rax
    xorq %rbx, %rbx
    xorq %rbp, %rbp
    xorq %r8, %r8
    xorq %r9, %r9
    xorq %r10, %r10
    xorq %r11, %r11
    xorq %r12, %r12
    xorq %r13, %r13
    xorq %r14, %r14
    xorq %r15, %r15

    iretq
.size enter_ring3, . - enter_ring3

/* int userspace_exec_trampoline(uint64_t entry, uint64_t user_rsp)
 * Calistirma oncesi cekirdek callee-saved yazmaclarini kaydeder.
 * Kullanici programi SYS_EXIT yaptiginda veya hata verdiginde buraya doner
 * ve exit_code degerini int olarak dondurur.
 */
.global userspace_exec_trampoline
.type userspace_exec_trampoline, @function
userspace_exec_trampoline:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %rsp, user_return_rsp(%rip)
    leaq .userspace_resume(%rip), %rax
    movq %rax, user_return_rip(%rip)

    xorq %rdx, %rdx      /* argc = 0 */
    xorq %rcx, %rcx      /* argv = NULL */
    call enter_ring3

.userspace_resume:
    cli
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs

    movq user_return_rsp(%rip), %rsp
    movq user_exit_code_slot(%rip), %rax

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    sti
    ret
.size userspace_exec_trampoline, . - userspace_exec_trampoline

/* void userspace_longjmp_exit(int exit_code) */
.global userspace_longjmp_exit
.type userspace_longjmp_exit, @function
userspace_longjmp_exit:
    movslq %edi, %rax
    movq %rax, user_exit_code_slot(%rip)
    movq user_return_rip(%rip), %rax
    jmp *%rax
.size userspace_longjmp_exit, . - userspace_longjmp_exit

/* int 0x80 (vektor 128) kesme giris noktasi
 * interrupt_frame_t duzeniyle birebir uyumlu:
 *   r15..rax, vector, error_code, rip, cs, rflags, rsp, ss
 */
.global isr128
.type isr128, @function
isr128:
    pushq $0             /* error_code = 0 */
    pushq $128           /* vector = 0x80 */

    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %rsp, %rdi      /* interrupt_frame_t* */
    cld
    call syscall_int80_dispatch

    /* Donus degeri zaten frame->rax icinde guncellendi */
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax

    addq $16, %rsp       /* vector + error_code temizle */
    iretq
.size isr128, . - isr128

/* Duzeltilmis SYSCALL giris noktasi (swapgs hatasi giderildi)
 * GOROS 2.4 IA32_KERNEL_GS_BASE MSR kurmadigi icin swapgs #GP/bozuk GS
 * olusturabiliyordu. Bu surum tek cekirdek (smp=1) icin guvenlidir.
 */
.section .bss
.align 8
syscall_fixed_krsp:
    .quad 0
syscall_fixed_ursp:
    .quad 0

.section .text
.global syscall_entry_fixed
.type syscall_entry_fixed, @function
syscall_entry_fixed:
    movq %rsp, syscall_fixed_ursp(%rip)
    movq syscall_fixed_krsp(%rip), %rsp

    pushq syscall_fixed_ursp(%rip)
    pushq %rcx           /* user RIP */
    pushq %r11           /* user RFLAGS */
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

    addq $8, %rsp        /* rax donus degerini koru */
    popq %rdi
    popq %rsi
    popq %rdx
    popq %r10
    popq %r8
    popq %r9
    popq %r11
    popq %rcx
    popq %rsp

    sysretq
.size syscall_entry_fixed, . - syscall_entry_fixed

.global syscall_fixed_set_kernel_stack
.type syscall_fixed_set_kernel_stack, @function
syscall_fixed_set_kernel_stack:
    movq %rdi, syscall_fixed_krsp(%rip)
    ret
.size syscall_fixed_set_kernel_stack, . - syscall_fixed_set_kernel_stack

.section .note.GNU-stack,"",@progbits
