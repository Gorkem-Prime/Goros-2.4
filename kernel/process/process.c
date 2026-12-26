#include "kernel.h"

/* GOROS Süreç Yöneticisi */

static process_t processes[PROCESS_MAX];
static uint32_t next_pid = 1;

/* Süreç yöneticisini başlat */

void process_initialize(void)
{
    memset(processes, 0, sizeof(processes));
    next_pid = 1;

    /* Çekirdek süreci (PID 0) */
    processes[0].pid = 0;
    processes[0].parent_pid = 0;
    strncpy(processes[0].name, "kernel", sizeof(processes[0].name) - 1);
    processes[0].state = PROCESS_STATE_RUNNING;
    processes[0].cr3 = read_cr3();
    processes[0].start_tick = 0;
}

/* Yeni süreç oluştur */

int process_create(const char* name, thread_entry_t entry, void* argument)
{
    if (name == NULL || entry == NULL)
        return GOROS_ERR_INVALID;

    uint32_t slot = PROCESS_MAX;

    for (uint32_t i = 0; i < PROCESS_MAX; i++)
    {
        if (processes[i].state == PROCESS_STATE_UNUSED ||
            processes[i].state == PROCESS_STATE_ZOMBIE)
        {
            slot = i;
            break;
        }
    }

    if (slot == PROCESS_MAX)
        return GOROS_ERR_FULL;

    uint32_t pid = next_pid++;

    if (pid == 0)
        pid = next_pid++;

    process_t* process = &processes[slot];

    memset(process, 0, sizeof(*process));
    process->pid = pid;
    process->parent_pid = 0;
    strncpy(process->name, name, sizeof(process->name) - 1);
    process->state = PROCESS_STATE_READY;
    process->cr3 = read_cr3();
    process->start_tick = scheduler_get_ticks();

    int tid = thread_create(pid, name, entry, argument, 1);

    if (tid < 0)
    {
        process->state = PROCESS_STATE_UNUSED;
        return tid;
    }

    return (int)pid;
}

/* Süreci sonlandır */

int process_exit(int exit_code)
{
    process_t* process = process_get_current();

    if (process == NULL)
        return exit_code;

    process->exit_code = exit_code;
    process->state = PROCESS_STATE_ZOMBIE;

    thread_exit();
    return exit_code;
}

void process_terminate(uint32_t pid, int exit_code)
{
    process_t* process = process_get_by_pid(pid);

    if (process == NULL || pid == 0)
        return;

    process->exit_code = exit_code;
    process->state = PROCESS_STATE_ZOMBIE;

    for (uint32_t i = 0; i < THREAD_MAX; i++)
    {
        thread_t* thread = thread_get_by_index(i);

        if (thread != NULL && thread->state != THREAD_STATE_UNUSED &&
            thread->pid == pid && thread != thread_current())
        {
            thread->state = THREAD_STATE_ZOMBIE;
        }
    }
}

process_t* process_get_by_pid(uint32_t pid)
{
    for (uint32_t i = 0; i < PROCESS_MAX; i++)
    {
        if (processes[i].state != PROCESS_STATE_UNUSED && processes[i].pid == pid)
            return &processes[i];
    }

    return NULL;
}

process_t* process_get_by_index(uint32_t index)
{
    if (index >= PROCESS_MAX)
        return NULL;

    return &processes[index];
}

process_t* process_get_current(void)
{
    thread_t* thread = thread_current();

    if (thread == NULL)
        return &processes[0];

    return process_get_by_pid(thread->pid);
}

uint32_t process_get_count(void)
{
    uint32_t count = 0;

    for (uint32_t i = 0; i < PROCESS_MAX; i++)
    {
        if (processes[i].state != PROCESS_STATE_UNUSED &&
            processes[i].state != PROCESS_STATE_ZOMBIE)
            count++;
    }

    return count;
}

const char* process_state_name(process_state_t state)
{
    switch (state)
    {
    case PROCESS_STATE_READY:     return "READY";
    case PROCESS_STATE_RUNNING:   return "RUNNING";
    case PROCESS_STATE_BLOCKED:   return "BLOCKED";
    case PROCESS_STATE_ZOMBIE:    return "ZOMBIE";
    default:                      return "UNUSED";
    }
}
