#include "kernel.h"

/* GOROS PCI Yapılandırma Erişimi */

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

static uint32_t pci_address(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset)
{
    return (uint32_t)((1U << 31) |
                      ((uint32_t)bus << 16) |
                      ((uint32_t)slot << 11) |
                      ((uint32_t)function << 8) |
                      (offset & 0xFC));
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset)
{
    outl(PCI_CONFIG_ADDRESS, pci_address(bus, slot, function, offset));
    return inl(PCI_CONFIG_DATA);
}

uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset)
{
    uint32_t value = pci_read32(bus, slot, function, offset & 0xFC);
    return (uint16_t)((value >> ((offset & 2) * 8)) & 0xFFFF);
}

uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset)
{
    uint32_t value = pci_read32(bus, slot, function, offset & 0xFC);
    return (uint8_t)((value >> ((offset & 3) * 8)) & 0xFF);
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint32_t value)
{
    outl(PCI_CONFIG_ADDRESS, pci_address(bus, slot, function, offset));
    outl(PCI_CONFIG_DATA, value);
}

void pci_write16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint16_t value)
{
    uint32_t address = pci_address(bus, slot, function, offset & 0xFC);
    uint32_t shift = (offset & 2) * 8;
    uint32_t current;

    outl(PCI_CONFIG_ADDRESS, address);
    current = inl(PCI_CONFIG_DATA);
    current = (current & ~(0xFFFFU << shift)) | ((uint32_t)value << shift);
    outl(PCI_CONFIG_DATA, current);
}

void pci_write8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint8_t value)
{
    uint32_t address = pci_address(bus, slot, function, offset & 0xFC);
    uint32_t shift = (offset & 3) * 8;
    uint32_t current;

    outl(PCI_CONFIG_ADDRESS, address);
    current = inl(PCI_CONFIG_DATA);
    current = (current & ~(0xFFU << shift)) | ((uint32_t)value << shift);
    outl(PCI_CONFIG_DATA, current);
}

static void pci_fill_device(pci_device_t* device, uint8_t bus, uint8_t slot, uint8_t function)
{
    uint32_t id = pci_read32(bus, slot, function, 0x00);
    uint32_t class_revision = pci_read32(bus, slot, function, 0x08);

    device->bus = bus;
    device->slot = slot;
    device->function = function;
    device->vendor_id = (uint16_t)(id & 0xFFFF);
    device->device_id = (uint16_t)((id >> 16) & 0xFFFF);
    device->revision = (uint8_t)(class_revision & 0xFF);
    device->prog_if = (uint8_t)((class_revision >> 8) & 0xFF);
    device->subclass = (uint8_t)((class_revision >> 16) & 0xFF);
    device->class_code = (uint8_t)((class_revision >> 24) & 0xFF);
}

static int pci_device_present(uint8_t bus, uint8_t slot, uint8_t function)
{
    uint16_t vendor = pci_read16(bus, slot, function, 0x00);
    return vendor != 0xFFFF && vendor != 0x0000;
}

void pci_initialize(void)
{
    /* PCI yapılandırma erişimi port tabanlıdır; ek hazırlık gerekmez. */
}

int pci_find_device(uint16_t vendor_id, uint16_t device_id, pci_device_t* out)
{
    for (uint16_t bus = 0; bus < 256; bus++)
    {
        for (uint8_t slot = 0; slot < 32; slot++)
        {
            if (!pci_device_present((uint8_t)bus, slot, 0))
                continue;

            uint8_t header_type = pci_read8((uint8_t)bus, slot, 0, 0x0E);
            uint8_t function_count = (header_type & 0x80) ? 8 : 1;

            for (uint8_t function = 0; function < function_count; function++)
            {
                if (!pci_device_present((uint8_t)bus, slot, function))
                    continue;

                uint16_t vendor = pci_read16((uint8_t)bus, slot, function, 0x00);
                uint16_t device = pci_read16((uint8_t)bus, slot, function, 0x02);

                if (vendor == vendor_id && device == device_id)
                {
                    if (out != NULL)
                        pci_fill_device(out, (uint8_t)bus, slot, function);

                    return 1;
                }
            }
        }
    }

    return 0;
}

int pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if, pci_device_t* out)
{
    for (uint16_t bus = 0; bus < 256; bus++)
    {
        for (uint8_t slot = 0; slot < 32; slot++)
        {
            if (!pci_device_present((uint8_t)bus, slot, 0))
                continue;

            uint8_t header_type = pci_read8((uint8_t)bus, slot, 0, 0x0E);
            uint8_t function_count = (header_type & 0x80) ? 8 : 1;

            for (uint8_t function = 0; function < function_count; function++)
            {
                if (!pci_device_present((uint8_t)bus, slot, function))
                    continue;

                pci_device_t device;
                pci_fill_device(&device, (uint8_t)bus, slot, function);

                if (device.class_code == class_code &&
                    (subclass == 0xFF || device.subclass == subclass) &&
                    (prog_if == 0xFF || device.prog_if == prog_if))
                {
                    if (out != NULL)
                        *out = device;

                    return 1;
                }
            }
        }
    }

    return 0;
}

uint32_t pci_get_bar(const pci_device_t* device, uint8_t bar_index)
{
    if (device == NULL || bar_index > 5)
        return 0;

    uint32_t bar = pci_read32(device->bus, device->slot, device->function,
                              (uint8_t)(0x10 + bar_index * 4));

    if (bar & 1)
        return bar & ~0x3U;

    return bar & ~0xFU;
}

uint64_t pci_get_bar64(const pci_device_t* device, uint8_t bar_index)
{
    if (device == NULL || bar_index > 4)
        return 0;

    uint32_t low = pci_read32(device->bus, device->slot, device->function,
                              (uint8_t)(0x10 + bar_index * 4));

    if ((low & 1) == 0 && ((low >> 1) & 0x3) == 0x2)
    {
        uint32_t high = pci_read32(device->bus, device->slot, device->function,
                                   (uint8_t)(0x10 + (bar_index + 1) * 4));

        return ((uint64_t)high << 32) | (low & ~0xFULL);
    }

    return (uint64_t)pci_get_bar(device, bar_index);
}

static void pci_set_command_bit(const pci_device_t* device, uint16_t bit)
{
    if (device == NULL)
        return;

    uint16_t command = pci_read16(device->bus, device->slot, device->function, 0x04);
    command |= bit;
    pci_write16(device->bus, device->slot, device->function, 0x04, command);
}

void pci_enable_bus_master(const pci_device_t* device)
{
    pci_set_command_bit(device, 0x0004);
}

void pci_enable_memory_space(const pci_device_t* device)
{
    pci_set_command_bit(device, 0x0002);
}

void pci_enable_io_space(const pci_device_t* device)
{
    pci_set_command_bit(device, 0x0001);
}
