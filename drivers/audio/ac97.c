#include "kernel.h"

/* GOROS Intel AC'97 PCI Ses Surucusu (PCI Class 0x04/0x01, orn. 8086:2415) */

#define AC97_NAM_RESET       0x00
#define AC97_NAM_MASTER_VOL  0x02
#define AC97_NAM_PCM_VOL     0x18

#define AC97_NABM_PO_BDBAR   0x10
#define AC97_NABM_PO_CIV     0x14
#define AC97_NABM_PO_LVI     0x15
#define AC97_NABM_PO_SR      0x16
#define AC97_NABM_PO_CR      0x1B
#define AC97_NABM_GLOB_CNT   0x2C

typedef struct GOROS_PACKED
{
    uint32_t addr;
    uint16_t length; /* ornek sayisi */
    uint16_t flags;  /* bit 15 = IOC, bit 14 = BUP */
} ac97_bdl_entry_t;

static int      ac97_present = 0;
static uint16_t ac97_nam = 0;
static uint16_t ac97_nabm = 0;
static ac97_bdl_entry_t ac97_bdl[32] GOROS_ALIGNED(16);

int ac97_initialize(void)
{
    ac97_present = 0;

    pci_device_t dev;
    if (pci_find_class(0x04, 0x01, 0x00, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint32_t bar0 = pci_get_bar(&dev, 0);
    uint32_t bar1 = pci_get_bar(&dev, 1);
    if ((bar0 & 1U) == 0 || (bar1 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    ac97_nam  = (uint16_t)(bar0 & ~0x3U);
    ac97_nabm = (uint16_t)(bar1 & ~0x3U);

    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    /* Cold reset */
    outl((uint16_t)(ac97_nabm + AC97_NABM_GLOB_CNT), 0x02U);
    for (volatile uint32_t i = 0; i < 50000U; i++) cpu_relax();

    /* Codec reset + ses seviyesi (0x0000 = 0 dB, maksimum ses) */
    outw((uint16_t)(ac97_nam + AC97_NAM_RESET), 0x0001);
    outw((uint16_t)(ac97_nam + AC97_NAM_MASTER_VOL), 0x0000);
    outw((uint16_t)(ac97_nam + AC97_NAM_PCM_VOL), 0x0000);

    memset(ac97_bdl, 0, sizeof(ac97_bdl));
    outl((uint16_t)(ac97_nabm + AC97_NABM_PO_BDBAR), (uint32_t)(uintptr_t)ac97_bdl);

    ac97_present = 1;
    log_info("Audio: AC'97 hazir (NAM=0x%x, NABM=0x%x)", ac97_nam, ac97_nabm);
    return GOROS_OK;
}

int ac97_is_present(void)
{
    return ac97_present;
}

void ac97_set_sample_rate(uint16_t rate)
{
    if (!ac97_present || rate == 0)
        return;
    /* Variable Rate Audio (VRA) ac ve on DAC ornekleme hizini ayarla. */
    uint16_t ext_ctrl = inw((uint16_t)(ac97_nam + 0x2A));
    outw((uint16_t)(ac97_nam + 0x2A), (uint16_t)(ext_ctrl | 0x0001U));
    outw((uint16_t)(ac97_nam + 0x2C), rate);
}

void ac97_set_volume(uint8_t volume)
{
    if (!ac97_present)
        return;
    if (volume > 100) volume = 100;
    if (volume == 0)
    {
        outw((uint16_t)(ac97_nam + AC97_NAM_MASTER_VOL), 0x8000U);
        outw((uint16_t)(ac97_nam + AC97_NAM_PCM_VOL), 0x8000U);
        return;
    }
    uint16_t att = (uint16_t)(((100U - (uint32_t)volume) * 31U) / 100U);
    uint16_t reg = (uint16_t)((att << 8) | att);
    outw((uint16_t)(ac97_nam + AC97_NAM_MASTER_VOL), reg);
    outw((uint16_t)(ac97_nam + AC97_NAM_PCM_VOL), reg);
}

int ac97_play_pcm16(const int16_t* samples, uint32_t sample_count)
{
    if (!ac97_present || samples == NULL || sample_count == 0)
        return GOROS_ERR_INVALID;

    uint32_t clamped = (sample_count > 65534U) ? 65534U : sample_count;
    ac97_bdl[0].addr   = (uint32_t)(uintptr_t)samples;
    ac97_bdl[0].length = (uint16_t)clamped;
    ac97_bdl[0].flags  = 0xC000U; /* IOC | BUP */

    outb((uint16_t)(ac97_nabm + AC97_NABM_PO_CR), 0x02); /* Reset stream */
    for (volatile uint32_t i = 0; i < 1000U; i++) cpu_relax();

    outl((uint16_t)(ac97_nabm + AC97_NABM_PO_BDBAR), (uint32_t)(uintptr_t)ac97_bdl);
    outb((uint16_t)(ac97_nabm + AC97_NABM_PO_LVI), 0);
    outb((uint16_t)(ac97_nabm + AC97_NABM_PO_CR), 0x01); /* RPBM = run */

    return GOROS_OK;
}
