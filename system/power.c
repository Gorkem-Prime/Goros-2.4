#include "kernel.h"

/* GOROS Güç Yönetimi */

void power_initialize(void)
{
    /*
     * ACPI güç yönetimi HAL katmanında (acpi_initialize) hazırlanır.
     * Burada ek güç politikası ayarları yapılabilir.
     */
}

void power_reboot(void)
{
    logging_log(LOG_LEVEL_WARN, "Sistem yeniden baslatiliyor...");
    hal_system_reboot();
}

void power_shutdown(void)
{
    logging_log(LOG_LEVEL_INFO, "Sistem kapatiliyor...");
    hal_system_shutdown();
}

void power_halt(void)
{
    cli();

    for (;;)
        hlt();
}
