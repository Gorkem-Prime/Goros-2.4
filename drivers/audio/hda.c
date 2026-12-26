#include "kernel.h"

/* GOROS Intel High Definition Audio (HDA) Surucusu (PCI Class 0x04/0x03) */

#define HDA_REG_GCAP         0x00
#define HDA_REG_GCTL         0x08
#define HDA_REG_STATESTS     0x0E
#define HDA_REG_CORBLBASE    0x40
#define HDA_REG_CORBUBASE    0x44
#define HDA_REG_CORBCTL      0x4C
#define HDA_REG_RIRBLBASE    0x50
#define HDA_REG_RIRBUBASE    0x54
#define HDA_REG_RIRBCTL      0x5C

static int      hda_present = 0;
static uint64_t hda_mmio = 0;
static uint16_t hda_codec_mask = 0;
static uint32_t hda_corb[256] GOROS_ALIGNED(128);
static uint64_t hda_rirb[256] GOROS_ALIGNED(128);

static uint32_t hda_read32(uint32_t reg)
{
    return *(volatile uint32_t*)(uintptr_t)(hda_mmio + reg);
}

static uint16_t hda_read16(uint32_t reg)
{
    return *(volatile uint16_t*)(uintptr_t)(hda_mmio + reg);
}

static void hda_write32(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t*)(uintptr_t)(hda_mmio + reg) = val;
}

static void hda_write8(uint32_t reg, uint8_t val)
{
    *(volatile uint8_t*)(uintptr_t)(hda_mmio + reg) = val;
}

int hda_initialize(void)
{
    hda_present = 0;
    hda_codec_mask = 0;

    pci_device_t dev;
    if (pci_find_class(0x04, 0x03, 0x00, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint64_t bar0 = pci_get_bar64(&dev, 0) & ~0xFULL;
    if (bar0 == 0 || bar0 >= 0x100000000ULL)
        return GOROS_ERR_IO;

    hda_mmio = bar0;
    pci_enable_memory_space(&dev);
    pci_enable_bus_master(&dev);

    for (uint64_t off = 0; off < 0x4000ULL; off += PAGE_SIZE)
    {
        if (!vmm_is_mapped(hda_mmio + off))
            vmm_map_page(hda_mmio + off, hda_mmio + off,
                         VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
    }

    /* Reset -> cikar */
    hda_write32(HDA_REG_GCTL, 0);
    for (volatile uint32_t i = 0; i < 50000U; i++) cpu_relax();
    hda_write32(HDA_REG_GCTL, 1);
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if (hda_read32(HDA_REG_GCTL) & 1U)
            break;
        cpu_relax();
    }

    /* CORB/RIRB halkalari */
    memset(hda_corb, 0, sizeof(hda_corb));
    memset(hda_rirb, 0, sizeof(hda_rirb));
    uint64_t corb_addr = (uint64_t)(uintptr_t)hda_corb;
    uint64_t rirb_addr = (uint64_t)(uintptr_t)hda_rirb;
    hda_write32(HDA_REG_CORBLBASE, (uint32_t)(corb_addr & 0xFFFFFFFFU));
    hda_write32(HDA_REG_CORBUBASE, (uint32_t)(corb_addr >> 32));
    hda_write32(HDA_REG_RIRBLBASE, (uint32_t)(rirb_addr & 0xFFFFFFFFU));
    hda_write32(HDA_REG_RIRBUBASE, (uint32_t)(rirb_addr >> 32));
    hda_write8(HDA_REG_CORBCTL, 0x02); /* Run */
    hda_write8(HDA_REG_RIRBCTL, 0x02); /* Run */

    hda_codec_mask = hda_read16(HDA_REG_STATESTS);
    hda_present = 1;

    log_info("Audio: Intel HDA hazir (MMIO=0x%llx, codecs=0x%04x)", hda_mmio, hda_codec_mask);
    return GOROS_OK;
}

int hda_is_present(void)
{
    return hda_present;
}

uint16_t hda_get_codec_mask(void)
{
    return hda_codec_mask;
}
