#ifndef GOROS_MEMORY_H
#define GOROS_MEMORY_H

#include "types.h"

/* Bellek yönetimi sabitleri */

#define PAGE_SIZE   4096ULL
#define PAGE_SHIFT  12
#define PAGE_MASK   (~(PAGE_SIZE - 1))

/* Sayfa eşleme bayrakları */

#define VMM_FLAG_PRESENT       (1ULL << 0)
#define VMM_FLAG_WRITABLE      (1ULL << 1)
#define VMM_FLAG_USER          (1ULL << 2)
#define VMM_FLAG_WRITE_THROUGH (1ULL << 3)
#define VMM_FLAG_CACHE_DISABLE (1ULL << 4)
#define VMM_FLAG_ACCESSED      (1ULL << 5)
#define VMM_FLAG_DIRTY         (1ULL << 6)
#define VMM_FLAG_HUGE          (1ULL << 7)
#define VMM_FLAG_GLOBAL        (1ULL << 8)
#define VMM_FLAG_NX            (1ULL << 63)

/* Fiziksel bellek yöneticisi (PMM) */

void pmm_initialize(const goros_memory_map_entry_t* memory_map, uint64_t entry_count);
uint64_t pmm_alloc_page(void);
void pmm_free_page(uint64_t address);
void pmm_reserve_region(uint64_t base, uint64_t length);
uint64_t pmm_get_total_pages(void);
uint64_t pmm_get_free_pages(void);
uint64_t pmm_get_used_pages(void);
uint64_t pmm_get_highest_address(void);

/* Sayfalama düşük seviye işlemleri (paging.S) */

void paging_load_cr3(uint64_t pml4_address);
uint64_t paging_read_cr3(void);
void paging_invalidate_tlb(uint64_t virtual_address);
void paging_reload_cr3(void);

/* Sanal bellek yöneticisi (VMM) */

void vmm_initialize(void);
int vmm_map_page(uint64_t virtual_address, uint64_t physical_address, uint64_t flags);
void vmm_unmap_page(uint64_t virtual_address);
uint64_t vmm_virtual_to_physical(uint64_t virtual_address);
int vmm_is_mapped(uint64_t virtual_address);
uint64_t vmm_get_kernel_pml4(void);
void vmm_load(void);

/* Çekirdek yığın yöneticisi (Heap) */

void heap_initialize(void);
void* kmalloc(size_t size);
void* kcalloc(size_t count, size_t size);
void* krealloc(void* pointer, size_t size);
void kfree(void* pointer);
size_t heap_get_used_bytes(void);
size_t heap_get_total_bytes(void);

#endif /* GOROS_MEMORY_H */
