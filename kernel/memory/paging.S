.section .text

/* CR3 yükleme: rdi = PML4 fiziksel adresi */
.global paging_load_cr3
.type paging_load_cr3, @function

paging_load_cr3:
    movq %rdi, %cr3
    ret

.size paging_load_cr3, . - paging_load_cr3

/* CR3 okuma */
.global paging_read_cr3
.type paging_read_cr3, @function

paging_read_cr3:
    movq %cr3, %rax
    ret

.size paging_read_cr3, . - paging_read_cr3

/* Tek sayfa TLB geçersiz kılma: rdi = sanal adres */
.global paging_invalidate_tlb
.type paging_invalidate_tlb, @function

paging_invalidate_tlb:
    invlpg (%rdi)
    ret

.size paging_invalidate_tlb, . - paging_invalidate_tlb

/* Tüm TLB'yi yenile (CR3'ü yeniden yükle) */
.global paging_reload_cr3
.type paging_reload_cr3, @function

paging_reload_cr3:
    movq %cr3, %rax
    movq %rax, %cr3
    ret

.size paging_reload_cr3, . - paging_reload_cr3

.section .note.GNU-stack,"",@progbits
