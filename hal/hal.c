#include "kernel.h"

/* GOROS Donanım Soyutlama Katmanı (HAL) */

#define HAL_MAX_DEVICES 32

static hal_device_t hal_devices[HAL_MAX_DEVICES];
static uint32_t hal_device_count = 0;

/* HAL başlatma */

void hal_initialize(void)
{
    memset(hal_devices, 0, sizeof(hal_devices));
    hal_device_count = 0;

    pci_initialize();
    acpi_initialize();
}

/* Cihaz kaydı */

int hal_register_device(const hal_device_t* device)
{
    if (device == NULL)
        return GOROS_ERR_INVALID;

    if (hal_device_count >= HAL_MAX_DEVICES)
        return GOROS_ERR_FULL;

    hal_devices[hal_device_count] = *device;
    hal_devices[hal_device_count].present = 1;
    hal_device_count++;

    return GOROS_OK;
}

const hal_device_t* hal_get_device(uint32_t index)
{
    if (index >= hal_device_count)
        return NULL;

    return &hal_devices[index];
}

const hal_device_t* hal_find_device(hal_device_type_t type)
{
    for (uint32_t i = 0; i < hal_device_count; i++)
    {
        if (hal_devices[i].present && hal_devices[i].type == type)
            return &hal_devices[i];
    }

    return NULL;
}

uint32_t hal_get_device_count(void)
{
    return hal_device_count;
}

uint64_t hal_get_uptime_ms(void)
{
    return scheduler_get_ticks();
}

/* COM1 seri konsol: 115200 8N1 */

#define SERIAL_COM1 0x3F8

void serial_initialize(void)
{
    outb(SERIAL_COM1 + 1, 0x00);
    outb(SERIAL_COM1 + 3, 0x80);
    outb(SERIAL_COM1 + 0, 0x0C);
    outb(SERIAL_COM1 + 1, 0x00);
    outb(SERIAL_COM1 + 3, 0x03);
    outb(SERIAL_COM1 + 2, 0xC7);
    outb(SERIAL_COM1 + 4, 0x0B);
}

void serial_putc(char c)
{
    for (uint32_t i = 0; i < 100000; i++)
    {
        if (inb(SERIAL_COM1 + 5) & 0x20)
            break;
    }

    if (c == '\n')
        outb(SERIAL_COM1, '\r');

    outb(SERIAL_COM1, (uint8_t)c);
}

void hal_cpu_halt(void)
{
    cli();

    for (;;)
        hlt();
}

void hal_system_reboot(void)
{
    cli();

    /* Klavye denetleyicisi üzerinden CPU sıfırlama */
    for (int i = 0; i < 100000; i++)
        io_wait();

    outb(0x64, 0xFE);

    for (int i = 0; i < 100000; i++)
        io_wait();

    /* ACPI / yonga seti sıfırlama (PCI 0xCF9) */
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);

    for (;;)
        hlt();
}

void hal_system_shutdown(void)
{
    cli();

    if (acpi_shutdown())
    {
        for (;;)
            hlt();
    }

    /* QEMU / Bochs güç kesme portları */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);

    for (;;)
        hlt();
}
