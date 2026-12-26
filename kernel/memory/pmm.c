#include "kernel.h"

/* GOROS Fiziksel Bellek Yöneticisi (Bitmap tabanlı) */

#define PMM_MAX_PAGES   (1ULL << 20)   /* 4 GiB adresleme alanı */
#define PMM_BITMAP_BITS (PMM_MAX_PAGES)
#define PMM_BITMAP_WORDS (PMM_BITMAP_BITS / 64)

static uint64_t pmm_bitmap[PMM_BITMAP_WORDS];
static uint64_t pmm_free_pages_count = 0;
static uint64_t pmm_total_pages_count = 0;
static uint64_t pmm_highest_page = 0;

static inline int pmm_bit_test(uint64_t page)
{
    return (pmm_bitmap[page / 64] & (1ULL << (page % 64))) != 0;
}

static inline void pmm_bit_set(uint64_t page)
{
    pmm_bitmap[page / 64] |= (1ULL << (page % 64));
}

static inline void pmm_bit_clear(uint64_t page)
{
    pmm_bitmap[page / 64] &= ~(1ULL << (page % 64));
}

static void pmm_mark_region_free(uint64_t base, uint64_t length)
{
    uint64_t start = GOROS_ALIGN_UP(base, PAGE_SIZE) / PAGE_SIZE;
    uint64_t end = GOROS_ALIGN_DOWN(base + length, PAGE_SIZE) / PAGE_SIZE;

    if (end > PMM_MAX_PAGES)
        end = PMM_MAX_PAGES;

    for (uint64_t page = start; page < end; page++)
    {
        if (pmm_bit_test(page))
        {
            pmm_bit_clear(page);
            pmm_free_pages_count++;
        }

        if (page + 1 > pmm_highest_page)
            pmm_highest_page = page + 1;
    }
}

/* Fiziksel bellek yöneticisini başlat */

void pmm_initialize(const goros_memory_map_entry_t* memory_map, uint64_t entry_count)
{
    /* Başlangıçta tüm sayfalar kullanılmış kabul edilir */
    for (uint64_t i = 0; i < PMM_BITMAP_WORDS; i++)
        pmm_bitmap[i] = 0xFFFFFFFFFFFFFFFFULL;

    pmm_free_pages_count = 0;
    pmm_total_pages_count = 0;
    pmm_highest_page = 0;

    if (memory_map == NULL || entry_count == 0)
    {
        /* QEMU varsayılan profil 2 GiB RAM ile başlatılır. Önyükleyici bellek haritası
         * bulunmadığında bu aralığı kullanılabilir varsay; kernel alanı ayrıca rezerve edilir. */
        pmm_mark_region_free(0x100000, 2ULL * 1024 * 1024 * 1024 - 0x100000);
    }
    else
    {
        for (uint64_t i = 0; i < entry_count; i++)
        {
            if (memory_map[i].type == GOROS_MEMORY_USABLE && memory_map[i].length > 0)
                pmm_mark_region_free(memory_map[i].base, memory_map[i].length);
        }
    }

    /* İlk 1 MiB (BIOS, IVT, VGA, bootloader) rezerve edilir */
    for (uint64_t page = 0; page < 256 && page < PMM_MAX_PAGES; page++)
    {
        if (!pmm_bit_test(page))
        {
            pmm_bit_set(page);
            pmm_free_pages_count--;
        }
    }

    pmm_total_pages_count = pmm_highest_page;
}

/* Bir fiziksel sayfa ayır */

uint64_t pmm_alloc_page(void)
{
    for (uint64_t i = 0; i < PMM_BITMAP_WORDS; i++)
    {
        if (pmm_bitmap[i] == 0xFFFFFFFFFFFFFFFFULL)
            continue;

        for (uint64_t bit = 0; bit < 64; bit++)
        {
            uint64_t page = i * 64 + bit;

            if (page >= PMM_MAX_PAGES)
                return 0;

            if (!pmm_bit_test(page))
            {
                pmm_bit_set(page);
                pmm_free_pages_count--;
                return page * PAGE_SIZE;
            }
        }
    }

    return 0;
}

/* Fiziksel sayfayı serbest bırak */

void pmm_free_page(uint64_t address)
{
    if (address < 0x100000 || (address & (PAGE_SIZE - 1)) != 0)
        return;

    uint64_t page = address / PAGE_SIZE;

    if (page >= PMM_MAX_PAGES)
        return;

    if (pmm_bit_test(page))
    {
        pmm_bit_clear(page);
        pmm_free_pages_count++;
    }
}

/* Bir bellek aralığını ayrılamaz olarak işaretle (çekirdek imajı vb.) */

void pmm_reserve_region(uint64_t base, uint64_t length)
{
    if (length == 0)
        return;

    uint64_t start = GOROS_ALIGN_DOWN(base, PAGE_SIZE) / PAGE_SIZE;
    uint64_t end = GOROS_ALIGN_UP(base + length, PAGE_SIZE) / PAGE_SIZE;

    if (end > PMM_MAX_PAGES)
        end = PMM_MAX_PAGES;

    for (uint64_t page = start; page < end; page++)
    {
        if (!pmm_bit_test(page))
        {
            pmm_bit_set(page);

            if (pmm_free_pages_count > 0)
                pmm_free_pages_count--;
        }
    }
}

uint64_t pmm_get_total_pages(void)
{
    return pmm_total_pages_count;
}

uint64_t pmm_get_free_pages(void)
{
    return pmm_free_pages_count;
}

uint64_t pmm_get_used_pages(void)
{
    return pmm_total_pages_count - pmm_free_pages_count;
}

uint64_t pmm_get_highest_address(void)
{
    return pmm_highest_page * PAGE_SIZE;
}
