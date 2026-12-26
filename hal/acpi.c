#include "kernel.h"

/* GOROS ACPI Desteği (RSDP / RSDT / XSDT / FADT / MADT) */

typedef struct GOROS_PACKED
{
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} acpi_rsdp_t;

typedef struct GOROS_PACKED
{
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_sdt_header_t;

static acpi_rsdp_t* acpi_rsdp = NULL;
static acpi_sdt_header_t* acpi_root_table = NULL;
static uint32_t acpi_root_entry_count = 0;
static int acpi_root_is_xsdt = 0;
static int acpi_ready = 0;
static uint32_t acpi_pm1a_control = 0;
static uint32_t acpi_pm1b_control = 0;
static uint32_t acpi_cpu_count = 1;

static int acpi_checksum_valid(const void* data, size_t length)
{
    const uint8_t* bytes = (const uint8_t*)data;
    uint8_t sum = 0;

    for (size_t i = 0; i < length; i++)
        sum = (uint8_t)(sum + bytes[i]);

    return sum == 0;
}

static acpi_rsdp_t* acpi_find_rsdp_range(uint64_t start, uint64_t length)
{
    for (uint64_t address = start; address + sizeof(acpi_rsdp_t) <= start + length; address += 16)
    {
        acpi_rsdp_t* candidate = (acpi_rsdp_t*)(uintptr_t)address;

        if (memcmp(candidate->signature, "RSD PTR ", 8) == 0 &&
            acpi_checksum_valid(candidate, 20))
            return candidate;
    }

    return NULL;
}

static acpi_rsdp_t* acpi_find_rsdp(void)
{
    uint16_t ebda_segment = *(volatile uint16_t*)(uintptr_t)0x40E;
    uint64_t ebda = (uint64_t)ebda_segment << 4;

    if (ebda != 0)
    {
        acpi_rsdp_t* rsdp = acpi_find_rsdp_range(ebda, 1024);

        if (rsdp != NULL)
            return rsdp;
    }

    return acpi_find_rsdp_range(0xE0000, 0x20000);
}

static acpi_sdt_header_t* acpi_root_entry(uint32_t index)
{
    if (acpi_root_table == NULL || index >= acpi_root_entry_count)
        return NULL;

    uint8_t* entries = (uint8_t*)acpi_root_table + sizeof(acpi_sdt_header_t);

    if (acpi_root_is_xsdt)
        return (acpi_sdt_header_t*)(uintptr_t)((uint64_t*)entries)[index];

    return (acpi_sdt_header_t*)(uintptr_t)((uint32_t*)entries)[index];
}

static acpi_sdt_header_t* acpi_find_table(const char* signature)
{
    for (uint32_t i = 0; i < acpi_root_entry_count; i++)
    {
        acpi_sdt_header_t* table = acpi_root_entry(i);

        if (table == NULL)
            continue;

        if (memcmp(table->signature, signature, 4) == 0)
            return table;
    }

    return NULL;
}

static void acpi_parse_fadt(acpi_sdt_header_t* fadt)
{
    if (fadt == NULL)
        return;

    uint8_t* raw = (uint8_t*)fadt;

    if (fadt->length >= 0x48)
    {
        acpi_pm1a_control = *(uint32_t*)(raw + 0x40);
        acpi_pm1b_control = *(uint32_t*)(raw + 0x44);
    }
}

static void acpi_parse_madt(acpi_sdt_header_t* madt)
{
    if (madt == NULL || madt->length < 44)
        return;

    uint8_t* raw = (uint8_t*)madt;
    uint32_t offset = 44;
    uint32_t count = 0;

    while (offset + 2 <= madt->length)
    {
        uint8_t type = raw[offset];
        uint8_t length = raw[offset + 1];

        if (length < 2 || offset + length > madt->length)
            break;

        if (type == 0 && length >= 8)
            count++;

        offset += length;
    }

    acpi_cpu_count = (count > 0) ? count : 1;
}

/* ACPI başlat */

int acpi_initialize(void)
{
    acpi_ready = 0;
    acpi_rsdp = acpi_find_rsdp();

    if (acpi_rsdp == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (acpi_rsdp->revision >= 2 && acpi_rsdp->xsdt_address != 0)
    {
        acpi_root_table = (acpi_sdt_header_t*)(uintptr_t)acpi_rsdp->xsdt_address;
        acpi_root_is_xsdt = 1;
    }
    else
    {
        acpi_root_table = (acpi_sdt_header_t*)(uintptr_t)acpi_rsdp->rsdt_address;
        acpi_root_is_xsdt = 0;
    }

    if (acpi_root_table == NULL || acpi_root_table->length < sizeof(acpi_sdt_header_t))
        return GOROS_ERR_INVALID;

    uint32_t entry_size = acpi_root_is_xsdt ? 8U : 4U;
    acpi_root_entry_count = (acpi_root_table->length - sizeof(acpi_sdt_header_t)) / entry_size;

    if (!acpi_checksum_valid(acpi_root_table, acpi_root_table->length))
        return GOROS_ERR_INVALID;

    acpi_parse_fadt(acpi_find_table("FACP"));
    acpi_parse_madt(acpi_find_table("APIC"));

    acpi_ready = 1;
    return GOROS_OK;
}

int acpi_is_available(void)
{
    return acpi_ready;
}

int acpi_shutdown(void)
{
    if (!acpi_ready || acpi_pm1a_control == 0)
        return 0;

    /* SLP_TYPa = 0 (yaygın QEMU/Bochs S5 değeri) */
    uint16_t value = (uint16_t)((0U << 10) | (1U << 13));

    outw((uint16_t)acpi_pm1a_control, value);

    if (acpi_pm1b_control != 0)
        outw((uint16_t)acpi_pm1b_control, value);

    return 1;
}

int acpi_reboot(void)
{
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);
    return 1;
}

uint32_t acpi_get_cpu_count(void)
{
    return acpi_cpu_count;
}
