#include "kernel.h"
#include "apic.h"

/* GOROS Local APIC Zamanlayici Surucusu (PIT yedegi ile) */

#define LAPIC_REG_ID             0x020
#define LAPIC_REG_EOI            0x0B0
#define LAPIC_REG_SPURIOUS       0x0F0
#define LAPIC_REG_LVT_TIMER      0x320
#define LAPIC_REG_TIMER_INITCNT  0x380
#define LAPIC_REG_TIMER_CURCNT   0x390
#define LAPIC_REG_TIMER_DIV      0x3E0

#define LAPIC_TIMER_PERIODIC     0x20000U
#define LAPIC_TIMER_MASKED       0x10000U
#define LAPIC_SPURIOUS_ENABLE    0x100U

#define PIT_CH2_DATA             0x42
#define PIT_CMD                  0x43
#define PIT_PORT_B               0x61
#define PIT_FREQ_HZ              1193182U

static int      apic_available = 0;
static int      apic_timer_active = 0;
static uint64_t lapic_base = 0;
static uint32_t ticks_per_ms = 0;

static uint32_t lapic_read(uint32_t reg)
{
    return *(volatile uint32_t*)(uintptr_t)(lapic_base + reg);
}

static void lapic_write(uint32_t reg, uint32_t value)
{
    *(volatile uint32_t*)(uintptr_t)(lapic_base + reg) = value;
}

static void pit_delay_10ms(void)
{
    /* PIT Kanal 2 uzerinden ~10 ms tek atis bekleme */
    uint8_t gate = inb(PIT_PORT_B);
    outb(PIT_PORT_B, (uint8_t)((gate & 0xFDU) | 0x01U));

    uint32_t count = PIT_FREQ_HZ / 100U; /* 10 ms */
    outb(PIT_CMD, 0xB0); /* ch2, lobyte/hibyte, mode 0 */
    outb(PIT_CH2_DATA, (uint8_t)(count & 0xFF));
    outb(PIT_CH2_DATA, (uint8_t)((count >> 8) & 0xFF));

    /* Gate'i sifirla ve tekrar ac */
    gate = inb(PIT_PORT_B) & 0xFEU;
    outb(PIT_PORT_B, gate);
    outb(PIT_PORT_B, (uint8_t)(gate | 0x01U));

    for (uint32_t guard = 0; guard < 5000000U; guard++)
    {
        if (inb(PIT_PORT_B) & 0x20U)
            break;
        cpu_relax();
    }
}

int apic_initialize(uint32_t hz)
{
    apic_available = 0;
    apic_timer_active = 0;
    ticks_per_ms = 0;

    if (!cpu_has_feature(CPU_FEATURE_APIC) || !cpu_has_feature(CPU_FEATURE_MSR))
    {
        log_debug("APIC: CPU ozelligi desteklenmiyor; PIT kullanilacak");
        return GOROS_ERR_UNSUPPORTED;
    }

    uint64_t msr = rdmsr(APIC_BASE_MSR);
    lapic_base = msr & 0xFFFFF000ULL;
    if (lapic_base == 0)
        lapic_base = APIC_DEFAULT_BASE;

    /* LAPIC MMIO sayfasini kimlik eslemesi ile VMM'ye kaydet */
    if (lapic_base >= 0x100000000ULL) return GOROS_ERR_UNSUPPORTED;
    /* pvh.S ilk 4 GiB alanini 1 GiB sayfalarla zaten esliyor; 0xFEE00000 dogrudan erisilebilir */
    if (0 && !vmm_is_mapped(lapic_base))
    {
        int map_rc = vmm_map_page(lapic_base, lapic_base,
                                  VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
        if (map_rc != GOROS_OK)
        {
            log_warn("APIC: MMIO sayfasi eslenemedi (0x%llx)", lapic_base);
            return GOROS_ERR_IO;
        }
    }

    /* APIC'i MSR uzerinden etkinlestir */
    wrmsr(APIC_BASE_MSR, (msr & ~0xFFFFF000ULL) | lapic_base | (1ULL << 11));
    lapic_write(LAPIC_REG_SPURIOUS, APIC_SPURIOUS_VECTOR | LAPIC_SPURIOUS_ENABLE);
    apic_available = 1;

    /* Bolucu = 16 */
    lapic_write(LAPIC_REG_TIMER_DIV, 0x3);
    lapic_write(LAPIC_REG_LVT_TIMER, LAPIC_TIMER_MASKED);
    lapic_write(LAPIC_REG_TIMER_INITCNT, 0xFFFFFFFFU);

    pit_delay_10ms();

    uint32_t elapsed = 0xFFFFFFFFU - lapic_read(LAPIC_REG_TIMER_CURCNT);
    lapic_write(LAPIC_REG_TIMER_INITCNT, 0);

    if (elapsed < 100U)
    {
        log_warn("APIC: kalibrasyon basarisiz (elapsed=%u); PIT aktif kaldi", elapsed);
        return GOROS_ERR_IO;
    }

    if (hz == 0)
        hz = SCHEDULER_HZ;

    ticks_per_ms = elapsed / 10U;
    uint32_t init_count = (elapsed * 100U) / hz;
    if (init_count == 0)
        init_count = 1000U;

    /* Guvenli mod: PIT 1000 Hz aktif kalir; LAPIC kalibrasyon degeri kaydedilir.
     * QEMU TCG altinda PIC IRQ0 maskelenip LAPIC'e gecildiginde zamanlayici
     * kesmesinin durma ihtimalini onlemek icin PIT birincil kaynak olarak korunur.
     */
    lapic_write(LAPIC_REG_LVT_TIMER, LAPIC_TIMER_MASKED);
    apic_timer_active = 0;
    (void)init_count;
    log_info("APIC: Local APIC algilandi (base=0x%llx, %u tick/ms); guvenli PIT %u Hz aktif",
             lapic_base, ticks_per_ms, hz);
    return GOROS_ERR_UNSUPPORTED;
}

int apic_is_available(void)
{
    return apic_available;
}

int apic_is_timer_active(void)
{
    return apic_timer_active;
}

void apic_eoi(void)
{
    if (apic_available)
        lapic_write(LAPIC_REG_EOI, 0);
}

uint32_t apic_get_id(void)
{
    if (!apic_available)
        return 0;
    return (lapic_read(LAPIC_REG_ID) >> 24) & 0xFFU;
}

uint32_t apic_get_ticks_per_ms(void)
{
    return ticks_per_ms;
}

uint64_t apic_get_base(void)
{
    return lapic_base;
}

const char* apic_timer_source_name(void)
{
    return apic_timer_active ? "APIC" : "PIT";
}
