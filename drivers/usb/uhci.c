#include "kernel.h"
#include "usb.h"

/* GOROS USB UHCI (Universal Host Controller Interface) Surucusu
 * PCI Class: 0x0C, Subclass: 0x03, Prog-IF: 0x00
 */

#define UHCI_REG_USBCMD      0x00
#define UHCI_REG_USBSTS      0x02
#define UHCI_REG_USBINTR     0x04
#define UHCI_REG_FRNUM       0x06
#define UHCI_REG_FRBASEADD   0x08
#define UHCI_REG_SOFMOD      0x0C
#define UHCI_REG_PORTSC1     0x10
#define UHCI_REG_PORTSC2     0x12

#define UHCI_CMD_RS          (1U << 0)
#define UHCI_CMD_HCRESET     (1U << 1)
#define UHCI_CMD_GRESET      (1U << 2)
#define UHCI_CMD_CF          (1U << 6)
#define UHCI_PORTSC_CCS      (1U << 0)
#define UHCI_PORTSC_PE       (1U << 2)
#define UHCI_PORTSC_PR       (1U << 9)

static usb_controller_info_t uhci_info;
static uint32_t uhci_frame_list[1024] GOROS_ALIGNED(4096);

int uhci_initialize(void)
{
    memset(&uhci_info, 0, sizeof(uhci_info));

    pci_device_t dev;
    if (pci_find_class(0x0C, 0x03, 0x00, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint32_t bar4 = pci_get_bar(&dev, 4);
    if ((bar4 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    uint16_t io_base = (uint16_t)(bar4 & ~0x1FU);
    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    /* Denetleyici sifirlama */
    outw((uint16_t)(io_base + UHCI_REG_USBCMD), UHCI_CMD_HCRESET);
    for (uint32_t i = 0; i < 50000U; i++)
    {
        if ((inw((uint16_t)(io_base + UHCI_REG_USBCMD)) & UHCI_CMD_HCRESET) == 0)
            break;
        cpu_relax();
    }

    /* Frame list tum girdileri terminate (bit 0 = 1) */
    for (uint32_t i = 0; i < 1024U; i++)
        uhci_frame_list[i] = 1U;

    outw((uint16_t)(io_base + UHCI_REG_USBINTR), 0x0000);
    outw((uint16_t)(io_base + UHCI_REG_FRNUM), 0x0000);
    outl((uint16_t)(io_base + UHCI_REG_FRBASEADD), (uint32_t)(uintptr_t)uhci_frame_list);
    outb((uint16_t)(io_base + UHCI_REG_SOFMOD), 0x40);

    /* Calistir */
    outw((uint16_t)(io_base + UHCI_REG_USBCMD), UHCI_CMD_RS | UHCI_CMD_CF);

    /* Root hub portlarini kontrol et */
    uint8_t connected = 0;
    for (uint8_t p = 0; p < 2; p++)
    {
        uint16_t port_reg = (uint16_t)(io_base + UHCI_REG_PORTSC1 + p * 2U);
        uint16_t st = inw(port_reg);
        if (st & UHCI_PORTSC_CCS)
        {
            connected++;
            /* Port reset */
            outw(port_reg, (uint16_t)(st | UHCI_PORTSC_PR));
            for (volatile uint32_t d = 0; d < 20000U; d++) cpu_relax();
            outw(port_reg, (uint16_t)(st & ~UHCI_PORTSC_PR));
            outw(port_reg, (uint16_t)(inw(port_reg) | UHCI_PORTSC_PE));
        }
    }

    uhci_info.type = USB_CTRL_UHCI;
    uhci_info.name = "UHCI";
    uhci_info.present = 1;
    uhci_info.base_addr = io_base;
    uhci_info.irq = pci_read8(dev.bus, dev.slot, dev.function, 0x3C);
    uhci_info.port_count = 2;
    uhci_info.connected_ports = connected;

    log_info("USB: UHCI denetleyici hazir (IO=0x%x, port=%u, bagli=%u)",
             io_base, uhci_info.port_count, connected);
    return GOROS_OK;
}

int uhci_is_present(void)
{
    return uhci_info.present;
}

void uhci_poll(void)
{
    if (!uhci_info.present)
        return;

    uint16_t io_base = (uint16_t)uhci_info.base_addr;
    uint8_t connected = 0;
    for (uint8_t p = 0; p < 2; p++)
    {
        uint16_t st = inw((uint16_t)(io_base + UHCI_REG_PORTSC1 + p * 2U));
        if (st & UHCI_PORTSC_CCS)
            connected++;
    }
    uhci_info.connected_ports = connected;
}

const usb_controller_info_t* uhci_get_info(void)
{
    return &uhci_info;
}
