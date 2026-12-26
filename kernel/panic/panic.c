#include "kernel.h"

/* GOROS çekirdek hata yönetimi */

void panic(const char* message)
{
    interrupts_disable();

    kprintf("\n*** GOROS PANIC ***\n");
    kprintf("%s\n", (message != NULL) ? message : "Bilinmeyen hata");
    kprintf("Sistem durduruldu.\n");

    for (;;)
    {
        cli();
        hlt();
    }
}

void panic_format(const char* format, ...)
{
    char buffer[512];
    va_list args;

    interrupts_disable();

    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    panic(buffer);
}

void panic_assert_fail(const char* expression, const char* file, int line)
{
    panic_format("Assertion basarisiz: %s (%s:%d)",
                 (expression != NULL) ? expression : "?",
                 (file != NULL) ? file : "?",
                 line);
}
