#include "kernel.h"
#include "wifi.h"

/* GOROS 2.4 - Intel iwlwifi Wi-Fi Surucu Altyapisi
 * Desteklenen PCI kimlikleri:
 *   8086:4222 - Intel PRO/Wireless 3945ABG
 *   8086:0083 - Intel Centrino Wireless-N 1000
 *   8086:0084 - Intel Centrino Wireless-N 1000
 *   8086:08B1 - Intel Dual Band Wireless-AC 7260
 *   8086:08B2 - Intel Dual Band Wireless-AC 7260
 */

#define IWL_VENDOR_ID        0x8086U
#define IWL_DEV_3945ABG      0x4222U
#define IWL_DEV_N1000_1      0x0083U
#define IWL_DEV_N1000_2      0x0084U
#define IWL_DEV_7260_1       0x08B1U
#define IWL_DEV_7260_2       0x08B2U

/* Ortak Intel CSR kayitlari */
#define IWL_CSR_HW_IF_CONFIG 0x000U
#define IWL_CSR_INT_MASK     0x00CU
#define IWL_CSR_GP_CNTRL     0x024U
#define IWL_CSR_HW_REV       0x028U

typedef struct
{
    uint16_t    device_id;
    const char* name;
    const char* firmware;
} iwl_chip_t;

static const iwl_chip_t iwl_chips[] =
{
    { IWL_DEV_3945ABG, "Intel 3945ABG",       "iwlwifi-3945-2.ucode" },
    { IWL_DEV_N1000_1, "Intel Centrino N-1000","iwlwifi-1000-5.ucode" },
    { IWL_DEV_N1000_2, "Intel Centrino N-1000","iwlwifi-1000-5.ucode" },
    { IWL_DEV_7260_1,  "Intel Wireless-AC 7260","iwlwifi-7260-17.ucode" },
    { IWL_DEV_7260_2,  "Intel Wireless-AC 7260","iwlwifi-7260-17.ucode" }
};

static wifi_driver_t iwl_drv;
static uint64_t      iwl_mmio = 0;
static uint32_t      iwl_hw_rev = 0;

static uint32_t iwl_read32(uint32_t reg)
{
    return *(volatile uint32_t*)(uintptr_t)(iwl_mmio + reg);
}

static void iwl_write32(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t*)(uintptr_t)(iwl_mmio + reg) = val;
}

static int iwl_scan(void)
{
    return GOROS_ERR_IO;
}

static int iwl_connect(const char* ssid, const char* passphrase)
{
    GOROS_UNUSED(ssid);
    GOROS_UNUSED(passphrase);
    return GOROS_ERR_IO;
}

static void iwl_disconnect(void)
{
    iwl_drv.connected_ssid[0] = '\0';
}

static void iwl_poll(void)
{
    /* Firmware yuklendikten sonra RX FH halkasi burada islenir */
}

int wifi_iwlwifi_initialize(void)
{
    pci_device_t dev;
    const iwl_chip_t* matched = NULL;

    for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(iwl_chips); i++)
    {
        if (pci_find_device(IWL_VENDOR_ID, iwl_chips[i].device_id, &dev) != 0)
        {
            matched = &iwl_chips[i];
            break;
        }
    }
    if (matched == NULL)
        return GOROS_ERR_NOT_FOUND;

    uint64_t bar0 = pci_get_bar64(&dev, 0) & ~0xFULL;
    if (bar0 == 0 || bar0 >= 0x100000000ULL)
        return GOROS_ERR_IO;

    iwl_mmio = bar0;
    pci_enable_memory_space(&dev);
    pci_enable_bus_master(&dev);

    for (uint64_t off = 0; off < 0x4000ULL; off += PAGE_SIZE)
    {
        if (!vmm_is_mapped(iwl_mmio + off))
            vmm_map_page(iwl_mmio + off, iwl_mmio + off,
                         VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
    }

    iwl_write32(IWL_CSR_INT_MASK, 0x00000000U);
    iwl_hw_rev = iwl_read32(IWL_CSR_HW_REV);

    memset(&iwl_drv, 0, sizeof(iwl_drv));
    iwl_drv.name = matched->name;
    iwl_drv.vendor_id = IWL_VENDOR_ID;
    iwl_drv.device_id = matched->device_id;
    iwl_drv.firmware_name = matched->firmware;
    iwl_drv.state = WIFI_STATE_NO_FIRMWARE;
    snprintf(iwl_drv.status_text, sizeof(iwl_drv.status_text),
             "Missing %s", matched->firmware);
    iwl_drv.scan = iwl_scan;
    iwl_drv.connect = iwl_connect;
    iwl_drv.disconnect = iwl_disconnect;
    iwl_drv.poll = iwl_poll;

    log_warn("WIFI: %s bulundu (HW_REV=0x%08x), firmware eksik: %s",
             matched->name, iwl_hw_rev, matched->firmware);
    wifi_register_driver(&iwl_drv);
    return GOROS_OK;
}
