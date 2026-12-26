#include "kernel.h"
#include "apic.h"
#include "pe64.h"

/* GOROS Zamanlayici (Preemptive Round-Robin, PIT / Local APIC 1000 Hz) */

#define PIT_CHANNEL0_DATA 0x40
#define PIT_COMMAND       0x43
#define PIT_FREQUENCY     1193182U

static thread_t* current_thread_ptr = NULL;
static thread_t* idle_thread_ptr = NULL;
static uint64_t scheduler_ticks = 0;
static uint32_t context_switches = 0;
static int scheduler_running = 0;
static volatile int need_reschedule = 0;
static uint64_t kernel_gs_base = 0;

/* Kayitli baglami degistir: rdi = eski rsp adresi, rsi = yeni rsp */
__attribute__((naked)) static void context_switch(uint64_t* old_rsp, uint64_t new_rsp)
{
    __asm__ volatile(
        "pushq %rbp\n\t"
        "pushq %rbx\n\t"
        "pushq %r12\n\t"
        "pushq %r13\n\t"
        "pushq %r14\n\t"
        "pushq %r15\n\t"
        "movq %rsp, (%rdi)\n\t"
        "movq %rsi, %rsp\n\t"
        "popq %r15\n\t"
        "popq %r14\n\t"
        "popq %r13\n\t"
        "popq %r12\n\t"
        "popq %rbx\n\t"
        "popq %rbp\n\t"
        "ret\n\t"
    );
}

/* Ilk is parcacigina gec */
__attribute__((naked, noreturn)) static void scheduler_enter_thread(uint64_t rsp)
{
    __asm__ volatile(
        "movq %rdi, %rsp\n\t"
        "popq %r15\n\t"
        "popq %r14\n\t"
        "popq %r13\n\t"
        "popq %r12\n\t"
        "popq %rbx\n\t"
        "popq %rbp\n\t"
        "ret\n\t"
    );
}

static void idle_thread(void* argument)
{
    GOROS_UNUSED(argument);

    for (;;)
    {
        sti();
        hlt();
    }
}

static uint32_t quantum_for(thread_t* thread)
{
    uint32_t priority = (thread->priority == 0) ? 1 : thread->priority;
    return 4 + priority * 2;
}

static thread_t* scheduler_pick_next(void)
{
    uint32_t start = 0;

    if (current_thread_ptr != NULL)
    {
        for (uint32_t i = 0; i < THREAD_MAX; i++)
        {
            thread_t* thread = thread_get_by_index(i);

            if (thread == current_thread_ptr)
            {
                start = (i + 1) % THREAD_MAX;
                break;
            }
        }
    }

    for (uint32_t step = 0; step < THREAD_MAX; step++)
    {
        thread_t* thread = thread_get_by_index((start + step) % THREAD_MAX);

        if (thread == NULL || thread->state != THREAD_STATE_READY)
            continue;

        if (thread == idle_thread_ptr)
            continue;

        return thread;
    }

    if (idle_thread_ptr != NULL && idle_thread_ptr != current_thread_ptr &&
        idle_thread_ptr->state == THREAD_STATE_READY)
        return idle_thread_ptr;

    if (current_thread_ptr != NULL && current_thread_ptr->state == THREAD_STATE_RUNNING)
        return current_thread_ptr;

    if (idle_thread_ptr != NULL)
        return idle_thread_ptr;

    return NULL;
}

/* Zamanlayici kesme isleyicisi (PIT veya Local APIC) */

static void timer_interrupt_handler(interrupt_frame_t* frame)
{
    GOROS_UNUSED(frame);

    if (apic_is_timer_active())
        apic_eoi();

    scheduler_tick();
}

/* Zamanlayiciyi baslat */

void scheduler_initialize(void)
{
    current_thread_ptr = NULL;
    idle_thread_ptr = NULL;
    scheduler_ticks = 0;
    context_switches = 0;
    scheduler_running = 0;
    need_reschedule = 0;
    kernel_gs_base = rdmsr(IA32_GS_BASE_MSR);

    /* PIT kanal 0: 1000 Hz (her zaman kurulu yedek) */
    uint32_t divisor = PIT_FREQUENCY / SCHEDULER_HZ;

    outb(PIT_COMMAND, 0x36);
    outb(PIT_CHANNEL0_DATA, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL0_DATA, (uint8_t)((divisor >> 8) & 0xFF));

    interrupts_register_handler(IRQ_TIMER_VECTOR, timer_interrupt_handler);

    /* Local APIC zamanlayici mevcutsa etkinlestir, yoksa PIT ile devam et */
    if (apic_initialize(SCHEDULER_HZ) == GOROS_OK)
        log_info("scheduler: preemptive zamanlayici kaynagi = APIC (%u Hz)", SCHEDULER_HZ);
    else
        log_info("scheduler: preemptive zamanlayici kaynagi = PIT (%u Hz)", SCHEDULER_HZ);

    int tid = thread_create(0, "idle", idle_thread, NULL, 0);

    if (tid > 0)
        idle_thread_ptr = thread_get_by_tid((uint32_t)tid);
}

/* Ilk is parcacigini calistir */

void scheduler_start(void)
{
    if (scheduler_running)
        return;

    cli();
    scheduler_running = 1;
    need_reschedule = 0;

    thread_t* next = scheduler_pick_next();

    if (next == NULL)
    {
        scheduler_running = 0;
        sti();
        return;
    }

    current_thread_ptr = next;
    next->state = THREAD_STATE_RUNNING;
    next->quantum = quantum_for(next);
    context_switches++;

    wrmsr(IA32_GS_BASE_MSR, next->gs_base ? next->gs_base : kernel_gs_base);

    scheduler_enter_thread(next->rsp);
}

/* Zamanlayici kesmesiyle cagirilir */

void scheduler_tick(void)
{
    scheduler_ticks++;

    for (uint32_t i = 0; i < THREAD_MAX; i++)
    {
        thread_t* thread = thread_get_by_index(i);

        if (thread == NULL)
            continue;

        if (thread->state == THREAD_STATE_SLEEPING &&
            scheduler_ticks >= thread->wake_tick)
        {
            thread->state = THREAD_STATE_READY;
        }
    }

    if (!scheduler_running)
        return;

    if (current_thread_ptr != NULL)
    {
        current_thread_ptr->cpu_ticks++;

        if (current_thread_ptr->quantum > 0)
            current_thread_ptr->quantum--;

        if (current_thread_ptr->quantum == 0)
            need_reschedule = 1;
    }

    if (need_reschedule)
        scheduler_schedule();
}

/* Siradaki is parcacigina gec (kesme guvenli) */

void scheduler_schedule(void)
{
    uint64_t rflags = read_rflags();
    cli();

    if (!scheduler_running)
    {
        if (rflags & (1ULL << 9)) sti();
        return;
    }

    need_reschedule = 0;

    thread_t* next = scheduler_pick_next();

    if (next == NULL)
    {
        if (rflags & (1ULL << 9)) sti();
        return;
    }

    if (next == current_thread_ptr)
    {
        next->quantum = quantum_for(next);
        if (rflags & (1ULL << 9)) sti();
        return;
    }

    thread_t* previous = current_thread_ptr;

    next->state = THREAD_STATE_RUNNING;
    next->quantum = quantum_for(next);
    context_switches++;

    if (previous == NULL)
    {
        current_thread_ptr = next;
        scheduler_enter_thread(next->rsp);
    }

    if (previous->state == THREAD_STATE_RUNNING)
        previous->state = THREAD_STATE_READY;

    uint64_t current_gs = rdmsr(IA32_GS_BASE_MSR);
    previous->gs_base = (current_gs == kernel_gs_base) ? 0 : current_gs;
    wrmsr(IA32_GS_BASE_MSR, next->gs_base ? next->gs_base : kernel_gs_base);

    current_thread_ptr = next;
    context_switch(&previous->rsp, next->rsp);

    if (rflags & (1ULL << 9))
        sti();
}

void scheduler_yield(void)
{
    uint64_t rflags = read_rflags();
    cli();

    if (!scheduler_running || current_thread_ptr == NULL)
    {
        if (rflags & (1ULL << 9)) sti();
        return;
    }

    current_thread_ptr->quantum = 0;
    need_reschedule = 1;
    scheduler_schedule();

    if (rflags & (1ULL << 9))
        sti();
}

thread_t* scheduler_get_current(void)
{
    return current_thread_ptr;
}

uint64_t scheduler_get_ticks(void)
{
    return scheduler_ticks;
}

uint32_t scheduler_get_context_switches(void)
{
    return context_switches;
}
