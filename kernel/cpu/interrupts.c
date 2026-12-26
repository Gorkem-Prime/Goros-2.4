#include "kernel.h"
#include "userspace.h"

/* GOROS Kesinti Yöneticisi */

#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1

#define PIC_EOI      0x20
#define PIC_READ_ISR 0x0B

#define INTERRUPT_VECTOR_COUNT 48

extern uint64_t isr_stub_table[INTERRUPT_VECTOR_COUNT];

static interrupt_handler_t handlers[256];
static uint64_t interrupt_count = 0;

static const char* exception_names[32] =
{
    "Divide Error", "Debug", "Non-Maskable Interrupt", "Breakpoint",
    "Overflow", "Bound Range Exceeded", "Invalid Opcode", "Device Not Available",
    "Double Fault", "Coprocessor Segment Overrun", "Invalid TSS",
    "Segment Not Present", "Stack-Segment Fault", "General Protection Fault",
    "Page Fault", "Reserved", "x87 Floating-Point Exception",
    "Alignment Check", "Machine Check", "SIMD Floating-Point Exception",
    "Virtualization Exception", "Control Protection Exception",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor Injection Exception", "VMM Communication Exception",
    "Security Exception", "Reserved"
};

/* 8259 PIC hazırlığı */

static void pic_remap(void)
{
    outb(PIC1_COMMAND, 0x11);
    io_wait();
    outb(PIC2_COMMAND, 0x11);
    io_wait();

    outb(PIC1_DATA, IRQ_BASE_VECTOR);
    io_wait();
    outb(PIC2_DATA, IRQ_BASE_VECTOR + 8);
    io_wait();

    outb(PIC1_DATA, 0x04);
    io_wait();
    outb(PIC2_DATA, 0x02);
    io_wait();

    outb(PIC1_DATA, 0x01);
    io_wait();
    outb(PIC2_DATA, 0x01);
    io_wait();

    /* Tüm IRQ hatlarını aç */
    outb(PIC1_DATA, 0x00);
    outb(PIC2_DATA, 0x00);
}

/* Kesinti yöneticisini başlat */

void interrupts_initialize(void)
{
    memset(handlers, 0, sizeof(handlers));

    idt_initialize();

    for (uint8_t vector = 0; vector < INTERRUPT_VECTOR_COUNT; vector++)
        idt_set_gate(vector, isr_stub_table[vector], 0x8E);

    idt_load(idt_get_descriptor());
    pic_remap();

    sti();
}

void interrupts_enable(void)
{
    sti();
}

void interrupts_disable(void)
{
    cli();
}

/* İşleyici kaydı */

void interrupts_register_handler(uint8_t vector, interrupt_handler_t handler)
{
    handlers[vector] = handler;
}

void interrupts_unregister_handler(uint8_t vector)
{
    handlers[vector] = NULL;
}

/* EOI gönder */

void interrupts_send_eoi(uint8_t irq)
{
    if (irq >= 8)
        outb(PIC2_COMMAND, PIC_EOI);

    outb(PIC1_COMMAND, PIC_EOI);
}

uint64_t interrupts_get_count(void)
{
    return interrupt_count;
}

/* Ortak kesinti dağıtıcısı */

void interrupt_dispatch(interrupt_frame_t* frame)
{
    uint64_t vector = frame->vector;

    interrupt_count++;

    if (vector >= INTERRUPT_VECTOR_COUNT)
        return;

    if (vector >= IRQ_BASE_VECTOR)
    {
        uint8_t irq = (uint8_t)(vector - IRQ_BASE_VECTOR);

        /* IRQ hattı için EOI işleyiciden önce gönderilir */
        interrupts_send_eoi(irq);

        if (handlers[vector] != NULL)
            handlers[vector](frame);

        return;
    }

    if (handlers[vector] != NULL)
    {
        handlers[vector](frame);
        return;
    }

    if (userspace_handle_exception(frame))
        return;

    const char* name = exception_names[vector];

    if (vector == 14)
    {
        panic_format("CPU Exception: %s (vector=%llu, error=0x%llx, rip=0x%llx, cr2=0x%llx)",
                     name, vector, frame->error_code, frame->rip, read_cr2());
    }

    panic_format("CPU Exception: %s (vector=%llu, error=0x%llx, rip=0x%llx)\n"
                 "  rax=0x%llx rcx=0x%llx rdx=0x%llx rbx=0x%llx\n"
                 "  rsp=0x%llx rbp=0x%llx rsi=0x%llx rdi=0x%llx\n"
                 "  r8 =0x%llx r9 =0x%llx r10=0x%llx r11=0x%llx",
                 name, vector, frame->error_code, frame->rip,
                 frame->rax, frame->rcx, frame->rdx, frame->rbx,
                 frame->rsp, frame->rbp, frame->rsi, frame->rdi,
                 frame->r8, frame->r9, frame->r10, frame->r11);
}
