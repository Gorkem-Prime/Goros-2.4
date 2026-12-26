#include "kernel.h"

/* GOROS Kesinti Tanımlayıcı Tablosu (IDT) */

#define IDT_ENTRY_COUNT 256

/* Kesinti kapıları: mevcut (0x8E), DPL=0, kesinti kapısı (0xE) */

#define IDT_GATE_INTERRUPT 0x8E
#define IDT_GATE_TRAP      0x8F
#define IDT_GATE_USER      0xEE

static idt_entry_t idt[IDT_ENTRY_COUNT];
static idt_descriptor_t idtr;

/* IDT hazırlığı */

void idt_initialize(void)
{
    memset(idt, 0, sizeof(idt));

    idtr.limit = (uint16_t)(sizeof(idt) - 1);
    idtr.base = (uint64_t)&idt[0];
}

/* Kapı kaydı */

void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t type_attr)
{
    idt_entry_t* entry = &idt[vector];

    entry->offset_low = (uint16_t)(handler & 0xFFFF);
    entry->selector = GDT_KERNEL_CODE;
    entry->ist = 0;
    entry->type_attr = type_attr;
    entry->offset_middle = (uint16_t)((handler >> 16) & 0xFFFF);
    entry->offset_high = (uint32_t)((handler >> 32) & 0xFFFFFFFF);
    entry->zero = 0;
}

/* IDT descriptor adresi */

const idt_descriptor_t* idt_get_descriptor(void)
{
    return &idtr;
}

const char* idt_gate_type_name(uint8_t type_attr)
{
    if (type_attr == IDT_GATE_INTERRUPT)
        return "interrupt";

    if (type_attr == IDT_GATE_TRAP)
        return "trap";

    if (type_attr == IDT_GATE_USER)
        return "user";

    return "custom";
}
