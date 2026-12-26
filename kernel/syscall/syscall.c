#include "kernel.h"

/* GOROS Sistem Çağrıları */

#define SYSCALL_STACK_SIZE 8192

extern void syscall_entry(void);

static uint8_t syscall_stack[SYSCALL_STACK_SIZE] GOROS_ALIGNED(16);

static int64_t syscall_write(int fd, const char* buffer, uint64_t count)
{
    if (fd != 1 && fd != 2)
        return GOROS_ERR_INVALID;

    if (buffer == NULL && count > 0)
        return GOROS_ERR_INVALID;

    for (uint64_t i = 0; i < count; i++)
        graphics_console_putc(buffer[i]);

    return (int64_t)count;
}

static int64_t syscall_read(char* buffer, uint64_t count)
{
    if (buffer == NULL && count > 0)
        return GOROS_ERR_INVALID;

    uint64_t read = 0;

    while (read < count)
    {
        char c = keyboard_getchar();

        if (c == 0)
            break;

        if (c == '\r')
            c = '\n';

        buffer[read++] = c;

        if (c == '\n')
            break;
    }

    return (int64_t)read;
}

static int64_t syscall_open(const char* path)
{
    if (path == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(path);

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    return (int64_t)(uintptr_t)node;
}

/* Sistem çağrı dağıtıcısı */

int64_t syscall_dispatch(syscall_frame_t* frame)
{
    if (frame == NULL)
        return GOROS_ERR_INVALID;

    switch (frame->rax)
    {
    case SYS_EXIT:
        return (int64_t)process_exit((int)frame->rdi);

    case SYS_WRITE:
        return syscall_write((int)frame->rdi, (const char*)(uintptr_t)frame->rsi, frame->rdx);

    case SYS_READ:
        return syscall_read((char*)(uintptr_t)frame->rdi, frame->rsi);

    case SYS_OPEN:
        return syscall_open((const char*)(uintptr_t)frame->rdi);

    case SYS_CLOSE:
        return GOROS_OK;

    case SYS_GETPID:
    {
        process_t* process = process_get_current();
        return (process != NULL) ? (int64_t)process->pid : GOROS_ERR_INVALID;
    }

    case SYS_SLEEP:
        thread_sleep(frame->rdi);
        return GOROS_OK;

    case SYS_YIELD:
        thread_yield();
        return GOROS_OK;

    case SYS_ALLOC:
    {
        void* memory = kmalloc((size_t)frame->rdi);
        return (memory != NULL) ? (int64_t)(uintptr_t)memory : GOROS_ERR_NOMEM;
    }

    case SYS_FREE:
        kfree((void*)(uintptr_t)frame->rdi);
        return GOROS_OK;

    case SYS_UPTIME:
        return (int64_t)scheduler_get_ticks();

    default:
        return GOROS_ERR_INVALID;
    }
}

/* Sistem çağrılarını başlat */

void syscall_initialize(void)
{
    uint64_t stack_top = ((uint64_t)(uintptr_t)syscall_stack + SYSCALL_STACK_SIZE) & ~0xFULL;

    syscall_init_asm((uint64_t)(uintptr_t)syscall_entry, stack_top);
}
