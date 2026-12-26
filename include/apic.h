#ifndef GOROS_APIC_H
#define GOROS_APIC_H

#include "types.h"

/* GOROS Local APIC Zamanlayici Arayuzu */

#define APIC_BASE_MSR         0x1B
#define APIC_DEFAULT_BASE     0xFEE00000ULL
#define APIC_SPURIOUS_VECTOR  0xFF
#define APIC_TIMER_VECTOR     32 /* PIT IRQ0 ile ayni zamanlayici vektoru */

int      apic_initialize(uint32_t hz);
int      apic_is_available(void);
int      apic_is_timer_active(void);
void     apic_eoi(void);
uint32_t apic_get_id(void);
uint32_t apic_get_ticks_per_ms(void);
uint64_t apic_get_base(void);
const char* apic_timer_source_name(void);

#endif /* GOROS_APIC_H */
