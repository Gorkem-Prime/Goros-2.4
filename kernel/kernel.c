
#include <stdint.h>
#include <stddef.h>

/* GOROS Kernel Configuration */

#define GOROS_KERNEL_NAME    "GOROS"
#define GOROS_KERNEL_VERSION "2.4"
#define GOROS_KERNEL_ARCH    "x86_64"

/* Kernel durumları */

typedef enum
{
    KERNEL_STATE_OFF = 0,
    KERNEL_STATE_INITIALIZING,
    KERNEL_STATE_RUNNING,
    KERNEL_STATE_PANIC
} kernel_state_t;

/* Kernel bilgileri */

typedef struct
{
    const char* name;
    const char* version;
    const char* architecture;
    kernel_state_t state;
} kernel_info_t;

/* Global kernel bilgisi */

static kernel_info_t kernel_info =
{
    GOROS_KERNEL_NAME,
    GOROS_KERNEL_VERSION,
    GOROS_KERNEL_ARCH,
    KERNEL_STATE_OFF
};

/* Kernel durumunu al */

kernel_state_t kernel_get_state(void)
{
    return kernel_info.state;
}

/* Kernel bilgilerini al */

const kernel_info_t* kernel_get_info(void)
{
    return &kernel_info;
}

/* Sistem başlatma (system/init.c) */
extern void system_initialize(void);

/* Kernel başlatma */

void kernel_initialize(void)
{
    kernel_info.state = KERNEL_STATE_INITIALIZING;

    system_initialize();

    kernel_info.state = KERNEL_STATE_RUNNING;
}

/* Kernel durdurma */

void kernel_halt(void)
{
    kernel_info.state = KERNEL_STATE_OFF;

    __asm__ volatile("cli");

    for (;;)
    {
        __asm__ volatile("hlt");
    }
}

/* Kernel panic */

void kernel_panic(void)
{
    kernel_info.state = KERNEL_STATE_PANIC;

    __asm__ volatile("cli");

    for (;;)
    {
        __asm__ volatile("hlt");
    }
}
