#include "kernel.h"

/* GOROS İş Parçacığı Yöneticisi */

static thread_t threads[THREAD_MAX];
static uint32_t active_thread_count = 0;
static uint32_t next_tid = 1;

/* İş parçacığı yöneticisini başlat */

void thread_initialize(void)
{
    memset(threads, 0, sizeof(threads));
    active_thread_count = 0;
    next_tid = 1;
}

/* İş parçacığı oluştur */

int thread_create(uint32_t pid, const char* name, thread_entry_t entry,
                  void* argument, uint32_t priority)
{
    if (entry == NULL)
        return GOROS_ERR_INVALID;

    uint32_t slot = THREAD_MAX;

    for (uint32_t i = 0; i < THREAD_MAX; i++)
    {
        if (threads[i].state == THREAD_STATE_UNUSED ||
            threads[i].state == THREAD_STATE_ZOMBIE)
        {
            slot = i;
            break;
        }
    }

    if (slot == THREAD_MAX)
        return GOROS_ERR_FULL;

    void* stack = kmalloc(THREAD_STACK_SIZE);

    if (stack == NULL)
        return GOROS_ERR_NOMEM;

    memset(stack, 0, THREAD_STACK_SIZE);

    uint64_t stack_top = ((uint64_t)(uintptr_t)stack + THREAD_STACK_SIZE) & ~0xFULL;
    /*
     * SysV ABI: fonksiyon girişinde rsp % 16 == 8 olmalıdır.
     * context_switch 6 kayıt + ret ile döndüğü için 8 bayt ek boşluk bırakılır.
     */
    uint64_t* sp = (uint64_t*)(uintptr_t)(stack_top - 8);

    *--sp = (uint64_t)(uintptr_t)thread_trampoline;   /* dönüş adresi */
    *--sp = 0;                                        /* rbp */
    *--sp = 0;                                        /* rbx */
    *--sp = 0;                                        /* r12 */
    *--sp = 0;                                        /* r13 */
    *--sp = 0;                                        /* r14 */
    *--sp = 0;                                        /* r15 */

    thread_t* thread = &threads[slot];

    memset(thread, 0, sizeof(*thread));
    thread->tid = next_tid++;
    thread->pid = pid;
    strncpy(thread->name, (name != NULL) ? name : "thread", sizeof(thread->name) - 1);
    thread->state = THREAD_STATE_READY;
    thread->rsp = (uint64_t)(uintptr_t)sp;
    thread->stack_base = stack;
    thread->stack_size = THREAD_STACK_SIZE;
    thread->entry = entry;
    thread->argument = argument;
    thread->priority = (priority == 0) ? 1 : priority;
    thread->quantum = 5 + thread->priority;

    active_thread_count++;

    process_t* process = process_get_by_pid(pid);

    if (process != NULL)
    {
        process->thread_count++;

        if (process->state == PROCESS_STATE_READY)
            process->state = PROCESS_STATE_READY;
    }

    return (int)thread->tid;
}

/* Yeni iş parçacığının giriş noktası */

void thread_trampoline(void)
{
    thread_t* self = thread_current();

    if (self != NULL && self->entry != NULL)
        self->entry(self->argument);

    thread_exit();
}

/* İş parçacığını sonlandır */

void thread_exit(void)
{
    thread_t* self = thread_current();

    if (self != NULL)
    {
        self->state = THREAD_STATE_ZOMBIE;

        if (active_thread_count > 0)
            active_thread_count--;

        process_t* process = process_get_by_pid(self->pid);

        if (process != NULL && process->thread_count > 0)
        {
            process->thread_count--;

            if (process->thread_count == 0 && self->pid != 0)
                process->state = PROCESS_STATE_ZOMBIE;
        }
    }

    scheduler_schedule();

    for (;;)
    {
        cli();
        hlt();
    }
}

thread_t* thread_current(void)
{
    return scheduler_get_current();
}

thread_t* thread_get_by_tid(uint32_t tid)
{
    for (uint32_t i = 0; i < THREAD_MAX; i++)
    {
        if (threads[i].state != THREAD_STATE_UNUSED && threads[i].tid == tid)
            return &threads[i];
    }

    return NULL;
}

thread_t* thread_get_by_index(uint32_t index)
{
    if (index >= THREAD_MAX)
        return NULL;

    return &threads[index];
}

uint32_t thread_get_count(void)
{
    return active_thread_count;
}

void thread_yield(void)
{
    scheduler_yield();
}

void thread_sleep(uint64_t milliseconds)
{
    if (milliseconds == 0)
    {
        thread_yield();
        return;
    }

    thread_t* self = thread_current();

    if (self == NULL)
        return;

    self->state = THREAD_STATE_SLEEPING;
    self->wake_tick = scheduler_get_ticks() + milliseconds;
    scheduler_schedule();
}
