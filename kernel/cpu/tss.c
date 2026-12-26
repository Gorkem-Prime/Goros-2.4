#include "userspace.h"

/* GOROS 2.4 - 64-bit TSS (Task State Segment) Yonetimi
 *
 * Ring 3 -> Ring 0 gecislerinde (int 0x80, IRQ, Page Fault, GPF) CPU,
 * yeni cekirdek yigini adresini tss.rsp0 alanindan yukler.
 */

#define TSS_KERNEL_STACK_SIZE 16384

static tss64_t kernel_tss GOROS_ALIGNED(16);
static uint8_t tss_rsp0_stack[TSS_KERNEL_STACK_SIZE] GOROS_ALIGNED(16);

void tss_initialize(void)
{
    memset(&kernel_tss, 0, sizeof(kernel_tss));

    uint64_t stack_top = ((uint64_t)(uintptr_t)tss_rsp0_stack + TSS_KERNEL_STACK_SIZE) & ~0xFULL;
    kernel_tss.rsp0 = stack_top;
    kernel_tss.iomap_base = (uint16_t)sizeof(tss64_t);

    /* GOROS 2.4 gdt.c icindeki mevcut gdt_set_tss / tss_load kullanilir */
    gdt_set_tss((uint64_t)(uintptr_t)&kernel_tss, (uint32_t)(sizeof(kernel_tss) - 1));
    tss_load(GDT_TSS);
}

void tss_set_kernel_stack(uint64_t rsp0)
{
    kernel_tss.rsp0 = rsp0 & ~0xFULL;
}

uint64_t tss_get_kernel_stack(void)
{
    return kernel_tss.rsp0;
}
