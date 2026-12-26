
#include <stdint.h>
#include <stddef.h>

/* GOROS GDT selector değerleri */

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   0x18
#define GDT_USER_CODE   0x20
#define GDT_TSS         0x28

#define GDT_ENTRY_COUNT 7

/* GDT descriptor */

typedef struct __attribute__((packed))
{
    uint16_t limit;
    uint64_t base;
} gdt_descriptor_t;

/* GDT segment entry */

typedef struct __attribute__((packed))
{
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_middle;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
} gdt_entry_t;

/* TSS descriptor için 64-bit yapı */

typedef struct __attribute__((packed))
{
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_middle;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
    uint32_t base_upper;
    uint32_t reserved;
} tss_descriptor_t;

/* GOROS GDT */

static gdt_entry_t gdt[GDT_ENTRY_COUNT];
static gdt_descriptor_t gdtr;

/* Segment oluştur */

static void gdt_set_entry(
    uint32_t index,
    uint32_t base,
    uint32_t limit,
    uint8_t access,
    uint8_t granularity)
{
    gdt[index].limit_low = limit & 0xFFFF;
    gdt[index].base_low = base & 0xFFFF;

    gdt[index].base_middle = (base >> 16) & 0xFF;

    gdt[index].access = access;

    gdt[index].granularity =
        ((limit >> 16) & 0x0F) |
        (granularity & 0xF0);

    gdt[index].base_high = (base >> 24) & 0xFF;
}

/* GDT hazırlığı */

void gdt_initialize(void)
{
    for (uint32_t i = 0; i < GDT_ENTRY_COUNT; i++)
    {
        gdt_set_entry(i, 0, 0, 0, 0);
    }

    /* Kernel Code */
    gdt_set_entry(
        1, 0, 0,
        0x9A,
        0x20
    );

    /* Kernel Data */
    gdt_set_entry(
        2, 0, 0,
        0x92,
        0x00
    );

    /* User Data */
    gdt_set_entry(
        3, 0, 0,
        0xF2,
        0x00
    );

    /* User Code */
    gdt_set_entry(
        4, 0, 0,
        0xFA,
        0x20
    );

    gdtr.limit = sizeof(gdt) - 1;
    gdtr.base = (uint64_t)&gdt;

    /* GDT yüklemesi gdt.S üzerinden yapılır. */
    extern void gdt_load(const void* descriptor);
    gdt_load(&gdtr);
}

/* TSS descriptor kaydı (64-bit TSS, iki GDT girdisi kaplar) */

void gdt_set_tss(uint64_t base, uint32_t limit)
{
    tss_descriptor_t* tss = (tss_descriptor_t*)&gdt[5];
    uint8_t* raw = (uint8_t*)tss;

    for (size_t i = 0; i < sizeof(tss_descriptor_t); i++)
        raw[i] = 0;

    tss->limit_low = (uint16_t)(limit & 0xFFFF);
    tss->base_low = (uint16_t)(base & 0xFFFF);
    tss->base_middle = (uint8_t)((base >> 16) & 0xFF);
    tss->access = 0x89;
    tss->granularity = (uint8_t)((limit >> 16) & 0x0F);
    tss->base_high = (uint8_t)((base >> 24) & 0xFF);
    tss->base_upper = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    tss->reserved = 0;
}

/* GDT descriptor adresi */

const gdt_descriptor_t* gdt_get_descriptor(void)
{
    return &gdtr;
}
