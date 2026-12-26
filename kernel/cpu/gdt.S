.section .text

/* GDT yükleme: rdi = gdt_descriptor_t adresi */
.global gdt_load
.type gdt_load, @function

gdt_load:
    lgdt (%rdi)

    /* Kernel kod segmentini yeniden yükle */
    pushq $0x08
    leaq .gdt_reload(%rip), %rax
    pushq %rax
    lretq

.gdt_reload:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    ret

.size gdt_load, . - gdt_load

/* TSS yükleme: di = TSS selector */
.global tss_load
.type tss_load, @function

tss_load:
    movw %di, %ax
    ltr %ax
    ret

.size tss_load, . - tss_load

.section .note.GNU-stack,"",@progbits
