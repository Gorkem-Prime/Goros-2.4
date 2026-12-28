#include "kernel.h"

/* GOROS Ensoniq AudioPCI (ES1371 / ES1373 / CT5880) PCI Ses Surucusu
 * VMware Workstation varsayilan ses karti (PCI 1274:1371). */

#define ES1371_VENDOR_ID        0x1274
#define ES1371_DEV_ES1371       0x1371
#define ES1371_DEV_ES1373       0x1373
#define ES1371_DEV_CT5880       0x5880

#define ES_REG_CONTROL          0x00
#define ES_REG_STATUS           0x04
#define ES_REG_MEM_PAGE         0x0C
#define ES_REG_1371_SMPRATE     0x10
#define ES_REG_1371_CODEC       0x14
#define ES_REG_LEGACY           0x18
#define ES_REG_SERIAL           0x20
#define ES_REG_PHANTOM_COUNT    0x28 /* Playback 2 Frame Count */
#define ES_REG_DAC2_FRAMEADR    0x38 /* Page 0x0C */
#define ES_REG_DAC2_FRAMECNT    0x3C /* Page 0x0C */

/* Control register bits */
#define ES_CTRL_DAC2_EN         (1U << 5)
#define ES_CTRL_SYNC_RES        (1U << 14)

/* Sample Rate Converter (0x10) */
#define ES_SRC_RAM_ADDR(a)      (((uint32_t)(a) & 0x7FU) << 25)
#define ES_SRC_RAM_WE           (1U << 24)
#define ES_SRC_RAM_BUSY         (1U << 23)
#define ES_SRC_DISABLE          (1U << 22)
#define ES_SRC_DIS_P2           (1U << 20)
#define ES_SRC_RAM_DATA(d)      ((uint32_t)(d) & 0xFFFFU)

#define ES_SRC_DAC2_TRUNCN      0x74
#define ES_SRC_DAC2_INTREGS     0x75
#define ES_SRC_DAC2_ACCUMFRAC   0x76
#define ES_SRC_DAC2_VFREQFRAC   0x77
#define ES_SRC_DAC2_VOL_L       0x7E
#define ES_SRC_DAC2_VOL_R       0x7F

/* AC'97 CODEC access (0x14) */
#define ES_CODEC_WIP            (1U << 30)
#define ES_CODEC_WRITE(a, d)    ((((uint32_t)(a) & 0x7FU) << 16) | ((uint32_t)(d) & 0xFFFFU))

/* Maximum DMA buffer: 65534 stereo 16-bit frames (~256 KiB) */
#define ES1371_BUF_SAMPLES      (65534U * 2U)

static int      es1371_present = 0;
static uint16_t es1371_io = 0;
static uint8_t  es1371_volume = 100;
static int      es1371_playing = 0;
static uint64_t es1371_stop_tick = 0;
static int16_t  es1371_dma_buf[ES1371_BUF_SAMPLES] GOROS_ALIGNED(64);

static void es1371_delay(uint32_t loops)
{
    for (volatile uint32_t i = 0; i < loops; i++)
        cpu_relax();
}

static uint32_t es1371_src_wait(void)
{
    for (uint32_t i = 0; i < 100000U; i++)
    {
        uint32_t val = inl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE));
        if ((val & ES_SRC_RAM_BUSY) == 0)
            return val;
        cpu_relax();
    }
    return 0;
}

static void es1371_src_write(uint8_t addr, uint16_t data)
{
    uint32_t cur = es1371_src_wait();
    uint32_t dis = cur & (ES_SRC_DISABLE | ES_SRC_DIS_P2);
    outl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE),
         dis | ES_SRC_RAM_ADDR(addr) | ES_SRC_RAM_WE | ES_SRC_RAM_DATA(data));
}

static void es1371_codec_wait(void)
{
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if ((inl((uint16_t)(es1371_io + ES_REG_1371_CODEC)) & ES_CODEC_WIP) == 0)
            return;
        cpu_relax();
    }
}

static void es1371_codec_write(uint8_t reg, uint16_t val)
{
    es1371_codec_wait();
    outl((uint16_t)(es1371_io + ES_REG_1371_CODEC), ES_CODEC_WRITE(reg, val));
}

static uint16_t es1371_vol_to_ac97(uint8_t volume)
{
    if (volume == 0)
        return 0x8000U; /* mute */
    if (volume > 100)
        volume = 100;
    /* 0 = 0 dB (max), 31 = -46.5 dB (quietest) */
    uint16_t att = (uint16_t)(((100U - (uint32_t)volume) * 31U) / 100U);
    return (uint16_t)((att << 8) | att);
}

void es1371_set_volume(uint8_t volume)
{
    if (volume > 100) volume = 100;
    es1371_volume = volume;
    if (!es1371_present)
        return;

    uint16_t ac97_vol = es1371_vol_to_ac97(volume);
    es1371_codec_write(0x02, ac97_vol); /* Master Volume */
    es1371_codec_write(0x04, ac97_vol); /* Headphone / Aux Out */
    es1371_codec_write(0x18, ac97_vol); /* PCM Out Volume */

    /* SRC linear volume: 0x0000 (mute) .. 0x1000 (1.0x) */
    uint16_t src_vol = (uint16_t)(((uint32_t)volume * 0x1000U) / 100U);
    es1371_src_write(ES_SRC_DAC2_VOL_L, src_vol);
    es1371_src_write(ES_SRC_DAC2_VOL_R, src_vol);
}

static void es1371_set_dac2_rate(uint32_t rate)
{
    if (rate < 4000U) rate = 4000U;
    if (rate > 48000U) rate = 48000U;

    /* ES1371 SRC: frequency = (rate << 16) / 3000 (OSDev / Ensoniq AudioPCI) */
    uint32_t freq = (uint32_t)((((uint64_t)rate << 16) + 1500ULL) / 3000ULL);
    uint32_t n = freq >> 16;
    uint32_t trunc_n = ((n << 4) | (n >> 1)) & 0xFFFFU;
    if (rate == 48000U)
        trunc_n = 0x100U;

    uint16_t src_vol = (uint16_t)(((uint32_t)es1371_volume * 0x1000U) / 100U);

    outl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE), ES_SRC_DIS_P2);
    es1371_src_write(ES_SRC_DAC2_TRUNCN, (uint16_t)trunc_n);
    es1371_src_write(ES_SRC_DAC2_INTREGS, (uint16_t)((freq >> 6) & 0xFC00U));
    es1371_src_write(ES_SRC_DAC2_ACCUMFRAC, 0x0000U);
    es1371_src_write(ES_SRC_DAC2_VFREQFRAC, (uint16_t)((freq >> 1) & 0x7FFFU));
    es1371_src_write(ES_SRC_DAC2_VOL_L, src_vol);
    es1371_src_write(ES_SRC_DAC2_VOL_R, src_vol);
    outl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE), 0x00000000U);
}

int es1371_initialize(void)
{
    es1371_present = 0;
    es1371_playing = 0;
    es1371_stop_tick = 0;

    pci_device_t dev;
    int found = 0;
    if (pci_find_device(ES1371_VENDOR_ID, ES1371_DEV_ES1371, &dev))
        found = 1;
    else if (pci_find_device(ES1371_VENDOR_ID, ES1371_DEV_ES1373, &dev))
        found = 1;
    else if (pci_find_device(ES1371_VENDOR_ID, ES1371_DEV_CT5880, &dev))
        found = 1;

    if (!found)
        return GOROS_ERR_NOT_FOUND;

    uint32_t bar0 = pci_read32(dev.bus, dev.slot, dev.function, 0x10);
    if ((bar0 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    es1371_io = (uint16_t)(bar0 & ~0x3U);
    if (es1371_io == 0)
        return GOROS_ERR_UNSUPPORTED;

    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    /* Controller reset & legacy disable */
    outl((uint16_t)(es1371_io + ES_REG_LEGACY), 0x00000000U);
    outl((uint16_t)(es1371_io + ES_REG_CONTROL), ES_CTRL_SYNC_RES);
    es1371_delay(20000U);
    outl((uint16_t)(es1371_io + ES_REG_CONTROL), 0x00000000U);
    outl((uint16_t)(es1371_io + ES_REG_STATUS), 0x00000020U);
    es1371_delay(20000U);

    /* Clear SRC RAM */
    outl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE), ES_SRC_DISABLE);
    for (uint8_t a = 0; a < 0x80U; a++)
        es1371_src_write(a, 0x0000U);
    outl((uint16_t)(es1371_io + ES_REG_1371_SMPRATE), 0x00000000U);

    /* Reset AC'97 CODEC & power up all sections */
    es1371_codec_write(0x00, 0x0000U);
    es1371_delay(50000U);
    es1371_codec_write(0x26, 0x0000U); /* Powerdown control: all ON */
    es1371_codec_write(0x06, 0x0000U); /* Mono Out: 0 dB */

    es1371_present = 1;
    es1371_set_dac2_rate(11025U);
    es1371_set_volume(es1371_volume);

    log_info("Audio: Ensoniq ES1371 hazir (IO=0x%x, VMware uyumlu)", es1371_io);
    return GOROS_OK;
}

int es1371_is_present(void)
{
    return es1371_present;
}

void es1371_stop(void)
{
    if (!es1371_present)
        return;
    es1371_playing = 0;
    outl((uint16_t)(es1371_io + ES_REG_CONTROL), 0x00000000U);
    outl((uint16_t)(es1371_io + ES_REG_SERIAL), 0x00000000U);
}

void es1371_tick(void)
{
    if (es1371_present && es1371_playing)
    {
        uint64_t now = scheduler_get_ticks();
        if (now >= es1371_stop_tick)
            es1371_stop();
    }
}

int es1371_play_u8_mono(const uint8_t* samples, uint32_t frames, uint32_t rate)
{
    if (!es1371_present || samples == NULL || frames == 0 || rate == 0)
        return GOROS_ERR_UNSUPPORTED;

    uint32_t max_frames = ES1371_BUF_SAMPLES / 2U;
    if (frames > max_frames)
        frames = max_frames;

    for (uint32_t i = 0; i < frames; i++)
    {
        int32_t centered = (int32_t)samples[i] - 128;
        int32_t scaled = centered * 256;
        if (scaled < -32768) scaled = -32768;
        if (scaled > 32767) scaled = 32767;
        es1371_dma_buf[i * 2U]      = (int16_t)scaled;
        es1371_dma_buf[i * 2U + 1U] = (int16_t)scaled;
    }

    uintptr_t phys = (uintptr_t)es1371_dma_buf;
    if (phys > 0xFFFFFFFFULL)
        return GOROS_ERR_UNSUPPORTED;

    es1371_stop();
    es1371_set_dac2_rate(rate);
    es1371_set_volume(es1371_volume);

    /* Page 0x0C holds Playback 2 DMA address & buffer size */
    outl((uint16_t)(es1371_io + ES_REG_MEM_PAGE), 0x0CU);
    outl((uint16_t)(es1371_io + ES_REG_DAC2_FRAMEADR), (uint32_t)phys);
    /* Size in DWORDs minus 1 (1 stereo 16-bit frame = 4 bytes) */
    uint32_t fc = (frames > 0) ? (frames - 1U) : 0U;
    outl((uint16_t)(es1371_io + ES_REG_DAC2_FRAMECNT), fc);
    outl((uint16_t)(es1371_io + ES_REG_PHANTOM_COUNT), fc);

    /* 16-bit stereo, looped, END_INC=2, NO IRQ (avoid spurious PCI IRQ) */
    outl((uint16_t)(es1371_io + ES_REG_SERIAL), 0x0020000CU);

    __asm__ volatile("sfence; mfence" ::: "memory");

    /* Start DAC2 playback */
    outl((uint16_t)(es1371_io + ES_REG_CONTROL), ES_CTRL_DAC2_EN);

    uint64_t dur_ms = ((uint64_t)frames * 1000ULL) / rate + 25ULL;
    es1371_stop_tick = scheduler_get_ticks() + dur_ms;
    es1371_playing = 1;
    return GOROS_OK;
}
