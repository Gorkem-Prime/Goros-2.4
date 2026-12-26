
#include <stdint.h>
#include <stddef.h>

/* GOROS CPU özellikleri */

#define CPU_FEATURE_FPU       (1ULL << 0)
#define CPU_FEATURE_TSC       (1ULL << 1)
#define CPU_FEATURE_MSR       (1ULL << 2)
#define CPU_FEATURE_PAE       (1ULL << 3)
#define CPU_FEATURE_APIC      (1ULL << 4)
#define CPU_FEATURE_SSE       (1ULL << 5)
#define CPU_FEATURE_SSE2      (1ULL << 6)
#define CPU_FEATURE_SSE3      (1ULL << 7)
#define CPU_FEATURE_AVX       (1ULL << 8)
#define CPU_FEATURE_LONG_MODE (1ULL << 9)

typedef struct
{
    char vendor[13];
    char brand[49];

    uint32_t max_basic_leaf;
    uint32_t max_extended_leaf;

    uint64_t features;

    uint32_t family;
    uint32_t model;
    uint32_t stepping;

} goros_cpu_info_t;

static goros_cpu_info_t cpu_info;

/* CPUID fonksiyonu */

static void cpuid(
    uint32_t leaf,
    uint32_t subleaf,
    uint32_t* eax,
    uint32_t* ebx,
    uint32_t* ecx,
    uint32_t* edx)
{
    __asm__ volatile(
        "cpuid"
        : "=a"(*eax),
          "=b"(*ebx),
          "=c"(*ecx),
          "=d"(*edx)
        : "a"(leaf),
          "c"(subleaf)
    );
}

/* CPU üretici bilgisini al */

static void cpu_get_vendor(void)
{
    uint32_t eax, ebx, ecx, edx;

    cpuid(0, 0, &eax, &ebx, &ecx, &edx);

    cpu_info.max_basic_leaf = eax;

    *(uint32_t*)&cpu_info.vendor[0] = ebx;
    *(uint32_t*)&cpu_info.vendor[4] = edx;
    *(uint32_t*)&cpu_info.vendor[8] = ecx;

    cpu_info.vendor[12] = '\0';
}

/* CPU marka bilgisini al */

static void cpu_get_brand(void)
{
    uint32_t eax, ebx, ecx, edx;

    cpuid(0x80000000, 0, &eax, &ebx, &ecx, &edx);

    cpu_info.max_extended_leaf = eax;

    if (eax < 0x80000004)
        return;

    uint32_t* brand = (uint32_t*)cpu_info.brand;

    for (uint32_t i = 0; i < 3; i++)
    {
        cpuid(0x80000002 + i, 0,
              &eax, &ebx, &ecx, &edx);

        brand[i * 4 + 0] = eax;
        brand[i * 4 + 1] = ebx;
        brand[i * 4 + 2] = ecx;
        brand[i * 4 + 3] = edx;
    }

    cpu_info.brand[48] = '\0';
}

/* CPU özelliklerini algıla */

static void cpu_detect_features(void)
{
    uint32_t eax, ebx, ecx, edx;

    if (cpu_info.max_basic_leaf >= 1)
    {
        cpuid(1, 0, &eax, &ebx, &ecx, &edx);

        if (edx & (1U << 0))
            cpu_info.features |= CPU_FEATURE_FPU;

        if (edx & (1U << 4))
            cpu_info.features |= CPU_FEATURE_TSC;

        if (edx & (1U << 5))
            cpu_info.features |= CPU_FEATURE_MSR;

        if (edx & (1U << 6))
            cpu_info.features |= CPU_FEATURE_PAE;

        if (edx & (1U << 9))
            cpu_info.features |= CPU_FEATURE_APIC;

        if (edx & (1U << 25))
            cpu_info.features |= CPU_FEATURE_SSE;

        if (edx & (1U << 26))
            cpu_info.features |= CPU_FEATURE_SSE2;

        if (ecx & (1U << 0))
            cpu_info.features |= CPU_FEATURE_SSE3;

        if (ecx & (1U << 28))
            cpu_info.features |= CPU_FEATURE_AVX;
    }

    if (cpu_info.max_extended_leaf >= 0x80000001)
    {
        cpuid(0x80000001, 0,
              &eax, &ebx, &ecx, &edx);

        if (edx & (1U << 29))
            cpu_info.features |= CPU_FEATURE_LONG_MODE;
    }
}

/* CPU aile/model bilgileri */

static void cpu_get_identification(void)
{
    uint32_t eax, ebx, ecx, edx;

    if (cpu_info.max_basic_leaf < 1)
        return;

    cpuid(1, 0, &eax, &ebx, &ecx, &edx);

    uint32_t base_family = (eax >> 8) & 0xF;
    uint32_t base_model = (eax >> 4) & 0xF;
    uint32_t ext_family = (eax >> 20) & 0xFF;
    uint32_t ext_model = (eax >> 16) & 0xF;

    cpu_info.family = base_family;
    cpu_info.model = base_model;
    cpu_info.stepping = eax & 0xF;

    if (base_family == 0xF)
        cpu_info.family += ext_family;

    if (base_family == 0x6 || base_family == 0xF)
        cpu_info.model += ext_model << 4;
}

/* CPU modülünü başlat */

void cpu_initialize(void)
{
    cpu_info = (goros_cpu_info_t){0};

    cpu_get_vendor();
    cpu_get_brand();
    cpu_get_identification();
    cpu_detect_features();
}

/* CPU bilgilerini döndür */

const goros_cpu_info_t* cpu_get_info(void)
{
    return &cpu_info;
}

/* CPU özelliği kontrolü */

int cpu_has_feature(uint64_t feature)
{
    return (cpu_info.features & feature) == feature;
}
