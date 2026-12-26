#include "kernel.h"

/* GOROS Sanal Bellek Yöneticisi (4 seviyeli x86_64 sayfalama) */

#define VMM_ENTRIES_PER_TABLE 512
#define VMM_ADDR_MASK         0x000FFFFFFFFFF000ULL
#define VMM_TABLE_FLAGS       (VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_USER)

static uint64_t* kernel_pml4 = NULL;

static uint64_t* vmm_alloc_table(void)
{
    uint64_t physical = pmm_alloc_page();

    if (physical == 0)
        return NULL;

    uint64_t* table = (uint64_t*)(uintptr_t)physical;
    memset(table, 0, PAGE_SIZE);
    return table;
}

static inline uint64_t* vmm_table_from_entry(uint64_t entry)
{
    return (uint64_t*)(uintptr_t)(entry & VMM_ADDR_MASK);
}

/* Sanal bellek yöneticisini başlat */

void vmm_initialize(void)
{
    kernel_pml4 = vmm_alloc_table();

    if (kernel_pml4 == NULL)
        panic("VMM: PML4 tablosu icin bellek ayrilamadi");

    /*
     * Mevcut önyükleyici sayfalama tablosu korunur.
     * Çekirdek eşlemeleri hazır olduğunda vmm_load() çağrılmalıdır.
     */
}

void vmm_load(void)
{
    if (kernel_pml4 != NULL)
        paging_load_cr3((uint64_t)(uintptr_t)kernel_pml4);
}

uint64_t vmm_get_kernel_pml4(void)
{
    return (uint64_t)(uintptr_t)kernel_pml4;
}

/* Sayfa eşle */

int vmm_map_page(uint64_t virtual_address, uint64_t physical_address, uint64_t flags)
{
    if (kernel_pml4 == NULL)
        return GOROS_ERR_INVALID;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1FF;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1FF;
    uint64_t pd_index = (virtual_address >> 21) & 0x1FF;
    uint64_t pt_index = (virtual_address >> 12) & 0x1FF;

    uint64_t* pdpt;

    if ((kernel_pml4[pml4_index] & VMM_FLAG_PRESENT) == 0)
    {
        pdpt = vmm_alloc_table();

        if (pdpt == NULL)
            return GOROS_ERR_NOMEM;

        kernel_pml4[pml4_index] = ((uint64_t)(uintptr_t)pdpt & VMM_ADDR_MASK) | VMM_TABLE_FLAGS;
    }
    else
    {
        pdpt = vmm_table_from_entry(kernel_pml4[pml4_index]);
    }

    uint64_t* pd;

    if ((pdpt[pdpt_index] & VMM_FLAG_PRESENT) == 0)
    {
        pd = vmm_alloc_table();

        if (pd == NULL)
            return GOROS_ERR_NOMEM;

        pdpt[pdpt_index] = ((uint64_t)(uintptr_t)pd & VMM_ADDR_MASK) | VMM_TABLE_FLAGS;
    }
    else
    {
        pd = vmm_table_from_entry(pdpt[pdpt_index]);
    }

    uint64_t* pt;

    if ((pd[pd_index] & VMM_FLAG_PRESENT) == 0)
    {
        pt = vmm_alloc_table();

        if (pt == NULL)
            return GOROS_ERR_NOMEM;

        pd[pd_index] = ((uint64_t)(uintptr_t)pt & VMM_ADDR_MASK) | VMM_TABLE_FLAGS;
    }
    else
    {
        pt = vmm_table_from_entry(pd[pd_index]);
    }

    pt[pt_index] = (physical_address & VMM_ADDR_MASK) | (flags | VMM_FLAG_PRESENT);

    paging_invalidate_tlb(virtual_address);
    return GOROS_OK;
}

/* Sayfa eşlemesini kaldır */

void vmm_unmap_page(uint64_t virtual_address)
{
    if (kernel_pml4 == NULL)
        return;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1FF;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1FF;
    uint64_t pd_index = (virtual_address >> 21) & 0x1FF;
    uint64_t pt_index = (virtual_address >> 12) & 0x1FF;

    if ((kernel_pml4[pml4_index] & VMM_FLAG_PRESENT) == 0)
        return;

    uint64_t* pdpt = vmm_table_from_entry(kernel_pml4[pml4_index]);

    if ((pdpt[pdpt_index] & VMM_FLAG_PRESENT) == 0)
        return;

    uint64_t* pd = vmm_table_from_entry(pdpt[pdpt_index]);

    if ((pd[pd_index] & VMM_FLAG_PRESENT) == 0)
        return;

    uint64_t* pt = vmm_table_from_entry(pd[pd_index]);

    if (pt[pt_index] & VMM_FLAG_PRESENT)
    {
        pt[pt_index] = 0;
        paging_invalidate_tlb(virtual_address);
    }
}

/* Sanal adres -> fiziksel adres */

uint64_t vmm_virtual_to_physical(uint64_t virtual_address)
{
    if (kernel_pml4 == NULL)
        return 0;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1FF;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1FF;
    uint64_t pd_index = (virtual_address >> 21) & 0x1FF;
    uint64_t pt_index = (virtual_address >> 12) & 0x1FF;

    if ((kernel_pml4[pml4_index] & VMM_FLAG_PRESENT) == 0)
        return 0;

    uint64_t* pdpt = vmm_table_from_entry(kernel_pml4[pml4_index]);

    if ((pdpt[pdpt_index] & VMM_FLAG_PRESENT) == 0)
        return 0;

    uint64_t* pd = vmm_table_from_entry(pdpt[pdpt_index]);

    if ((pd[pd_index] & VMM_FLAG_PRESENT) == 0)
        return 0;

    if (pd[pd_index] & VMM_FLAG_HUGE)
        return (pd[pd_index] & VMM_ADDR_MASK) | (virtual_address & 0x1FFFFFULL);

    uint64_t* pt = vmm_table_from_entry(pd[pd_index]);

    if ((pt[pt_index] & VMM_FLAG_PRESENT) == 0)
        return 0;

    return (pt[pt_index] & VMM_ADDR_MASK) | (virtual_address & 0xFFFULL);
}

int vmm_is_mapped(uint64_t virtual_address)
{
    return vmm_virtual_to_physical(virtual_address) != 0;
}
