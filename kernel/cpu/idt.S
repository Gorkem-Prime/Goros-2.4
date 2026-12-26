.section .text

/* IDT yükleme: rdi = idt_descriptor_t adresi */
.global idt_load
.type idt_load, @function

idt_load:
    lidt (%rdi)
    ret

.size idt_load, . - idt_load

.section .note.GNU-stack,"",@progbits
