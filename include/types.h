#ifndef GOROS_TYPES_H
#define GOROS_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

/* GOROS temel tür kısayolları */

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;

#ifndef UINTPTR_MAX
typedef uint64_t uintptr_t;
typedef int64_t  intptr_t;
#endif

/* Derleyici yardımcıları */

#define GOROS_PACKED        __attribute__((packed))
#define GOROS_ALIGNED(n)    __attribute__((aligned(n)))
#define GOROS_UNUSED(x)     ((void)(x))
#define GOROS_NORETURN      __attribute__((noreturn))
#define GOROS_INLINE        static inline

#define GOROS_ARRAY_SIZE(a)    (sizeof(a) / sizeof((a)[0]))
#define GOROS_MIN(a, b)        (((a) < (b)) ? (a) : (b))
#define GOROS_MAX(a, b)        (((a) > (b)) ? (a) : (b))
#define GOROS_BIT(n)           (1ULL << (n))
#define GOROS_ALIGN_UP(v, a)   (((v) + ((a) - 1)) & ~((uint64_t)(a) - 1))
#define GOROS_ALIGN_DOWN(v, a) ((v) & ~((uint64_t)(a) - 1))

/* GOROS durum kodları */

typedef enum
{
    GOROS_OK              = 0,
    GOROS_ERR_INVALID     = -1,
    GOROS_ERR_NOMEM       = -2,
    GOROS_ERR_NOT_FOUND   = -3,
    GOROS_ERR_IO          = -4,
    GOROS_ERR_BUSY        = -5,
    GOROS_ERR_UNSUPPORTED = -6,
    GOROS_ERR_FULL        = -7,
    GOROS_ERR_EXISTS      = -8,
    GOROS_ERR_PERM        = -9,
    GOROS_ERR_TIMEOUT     = -10
} goros_status_t;

/* Önyükleyiciden gelen bellek haritası kaydı */

typedef struct GOROS_PACKED
{
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
} goros_memory_map_entry_t;

#define GOROS_MEMORY_USABLE       1
#define GOROS_MEMORY_RESERVED     2
#define GOROS_MEMORY_ACPI_RECLAIM 3
#define GOROS_MEMORY_ACPI_NVS     4
#define GOROS_MEMORY_BAD          5

/* Port G/Ç yardımcıları */

GOROS_INLINE void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

GOROS_INLINE uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

GOROS_INLINE void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

GOROS_INLINE uint16_t inw(uint16_t port)
{
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

GOROS_INLINE void outl(uint16_t port, uint32_t value)
{
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

GOROS_INLINE uint32_t inl(uint16_t port)
{
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

GOROS_INLINE void io_wait(void)
{
    outb(0x80, 0);
}

/* İşlemci kontrol yardımcıları */

GOROS_INLINE void cli(void)
{
    __asm__ volatile("cli" ::: "memory");
}

GOROS_INLINE void sti(void)
{
    __asm__ volatile("sti" ::: "memory");
}

GOROS_INLINE void hlt(void)
{
    __asm__ volatile("hlt");
}

GOROS_INLINE void cpu_relax(void)
{
    __asm__ volatile("pause");
}

GOROS_INLINE uint64_t read_rflags(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) :: "memory");
    return flags;
}

GOROS_INLINE uint64_t rdmsr(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

GOROS_INLINE void wrmsr(uint32_t msr, uint64_t value)
{
    __asm__ volatile("wrmsr"
                     : : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32)));
}

GOROS_INLINE uint64_t read_cr0(void)
{
    uint64_t value;
    __asm__ volatile("movq %%cr0, %0" : "=r"(value));
    return value;
}

GOROS_INLINE void write_cr0(uint64_t value)
{
    __asm__ volatile("movq %0, %%cr0" : : "r"(value) : "memory");
}

GOROS_INLINE uint64_t read_cr2(void)
{
    uint64_t value;
    __asm__ volatile("movq %%cr2, %0" : "=r"(value));
    return value;
}

GOROS_INLINE uint64_t read_cr3(void)
{
    uint64_t value;
    __asm__ volatile("movq %%cr3, %0" : "=r"(value));
    return value;
}

GOROS_INLINE void write_cr3(uint64_t value)
{
    __asm__ volatile("movq %0, %%cr3" : : "r"(value) : "memory");
}

#endif /* GOROS_TYPES_H */
