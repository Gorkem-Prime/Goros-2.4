#include "kernel.h"
#include "usb.h"

/* GOROS USB xHCI (eXtensible Host Controller Interface) Surucusu
 * PCI Class: 0x0C, Subclass: 0x03, Prog-IF: 0x30
 */

#define XHCI_CAP_CAPLENGTH   0x00
#define XHCI_CAP_HCSPARAMS1  0x04

#define XHCI_OP_USBCMD       0x00
#define XHCI_OP_USBSTS       0x04
#define XHCI_OP_CRCR         0x18
#define XHCI_OP_DCBAAP       0x30
#define XHCI_OP_CONFIG       0x38
#define XHCI_OP_PORTSC_BASE  0x400

#define XHCI_CMD_RS          (1U << 0)
#define XHCI_CMD_HCRST       (1U << 1)
#define XHCI_STS_CNR         (1U << 11)
#define XHCI_PORTSC_CCS      (1U << 0)

static usb_controller_info_t xhci_info;
static uint64_t xhci_op_base = 0;
static uint64_t xhci_dcbaa[64] GOROS_ALIGNED(64);
static uint64_t xhci_cmd_ring[32] GOROS_ALIGNED(64);

static uint32_t xhci_read32(uint64_t addr)
{
    return *(volatile uint32_t*)(uintptr_t)addr;
}

static void xhci_write32(uint64_t addr, uint32_t val)
{
    *(volatile uint32_t*)(uintptr_t)addr = val;
}

static void xhci_write64(uint64_t addr, uint64_t val)
{
    *(volatile uint32_t*)(uintptr_t)addr = (uint32_t)(val & 0xFFFFFFFFU);
    *(volatile uint32_t*)(uintptr_t)(addr + 4) = (uint32_t)(val >> 32);
}

int xhci_initialize(void)
{
    memset(&xhci_info, 0, sizeof(xhci_info));

    pci_device_t dev;
    if (pci_find_class(0x0C, 0x03, 0x30, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint64_t bar0 = pci_get_bar64(&dev, 0) & ~0xFULL;
    if (bar0 == 0 || bar0 >= 0x100000000ULL)
        return GOROS_ERR_IO;

    pci_enable_memory_space(&dev);
    pci_enable_bus_master(&dev);

    /* Ilk 64 KiB MMIO alanini esle */
    for (uint64_t off = 0; off < 0x10000ULL; off += PAGE_SIZE)
    {
        if (!vmm_is_mapped(bar0 + off))
            vmm_map_page(bar0 + off, bar0 + off,
                         VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
    }

    uint8_t  cap_len = *(volatile uint8_t*)(uintptr_t)(bar0 + XHCI_CAP_CAPLENGTH);
    uint32_t hcsparams1 = xhci_read32(bar0 + XHCI_CAP_HCSPARAMS1);
    uint8_t  max_slots = (uint8_t)(hcsparams1 & 0xFFU);
    uint8_t  max_ports = (uint8_t)((hcsparams1 >> 24) & 0xFFU);

    xhci_op_base = bar0 + cap_len;

    /* CNR sifirlanana kadar bekle */
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if ((xhci_read32(xhci_op_base + XHCI_OP_USBSTS) & XHCI_STS_CNR) == 0)
            break;
        cpu_relax();
    }

    /* Reset */
    xhci_write32(xhci_op_base + XHCI_OP_USBCMD, XHCI_CMD_HCRST);
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if ((xhci_read32(xhci_op_base + XHCI_OP_USBCMD) & XHCI_CMD_HCRST) == 0)
            break;
        cpu_relax();
    }

    memset(xhci_dcbaa, 0, sizeof(xhci_dcbaa));
    memset(xhci_cmd_ring, 0, sizeof(xhci_cmd_ring));

    uint32_t slots_cfg = (max_slots > 32U) ? 32U : max_slots;
    xhci_write32(xhci_op_base + XHCI_OP_CONFIG, slots_cfg);
    xhci_write64(xhci_op_base + XHCI_OP_DCBAAP, (uint64_t)(uintptr_t)xhci_dcbaa);
    xhci_write64(xhci_op_base + XHCI_OP_CRCR, ((uint64_t)(uintptr_t)xhci_cmd_ring) | 1ULL);

    /* Port durumlarini kontrol et */
    uint8_t connected = 0;
    for (uint8_t p = 0; p < max_ports && p < 16U; p++)
    {
        uint32_t portsc = xhci_read32(xhci_op_base + XHCI_OP_PORTSC_BASE + (uint64_t)p * 0x10ULL);
        if (portsc & XHCI_PORTSC_CCS)
            connected++;
    }

    xhci_info.type = USB_CTRL_XHCI;
    xhci_info.name = "xHCI";
    xhci_info.present = 1;
    xhci_info.mmio_base = bar0;
    xhci_info.irq = pci_read8(dev.bus, dev.slot, dev.function, 0x3C);
    xhci_info.port_count = max_ports;
    xhci_info.connected_ports = connected;

    log_info("USB: xHCI denetleyici hazir (MMIO=0x%llx, port=%u, bagli=%u)",
             bar0, max_ports, connected);
    return GOROS_OK;
}

int xhci_is_present(void)
{
    return xhci_info.present;
}

void xhci_poll(void)
{
    if (!xhci_info.present || xhci_op_base == 0)
        return;

    uint8_t connected = 0;
    for (uint8_t p = 0; p < xhci_info.port_count && p < 16U; p++)
    {
        uint32_t portsc = xhci_read32(xhci_op_base + XHCI_OP_PORTSC_BASE + (uint64_t)p * 0x10ULL);
        if (portsc & XHCI_PORTSC_CCS)
            connected++;
    }
    xhci_info.connected_ports = connected;
}

const usb_controller_info_t* xhci_get_info(void)
{
    return &xhci_info;
}
