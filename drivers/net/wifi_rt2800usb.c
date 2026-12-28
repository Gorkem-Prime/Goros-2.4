#include "kernel.h"
#include "usb.h"
#include "wifi.h"

/* GOROS 2.4 - Ralink / MediaTek RT5370 / RT3070 USB Wi-Fi (rt2800usb)
 * Desteklenen USB kimlikleri:
 *   148F:5370 - Ralink RT5370
 *   148F:3070 - Ralink RT3070
 *
 * Not: Gercek USB paket alisverisi icin cekirdek USB yiginina
 * control/bulk transfer API'si eklenmelidir (mevcut suruculer sadece HID).
 */

#define RT2800_VENDOR_RALINK   0x148FU
#define RT2800_PID_RT3070      0x3070U
#define RT2800_PID_RT5370      0x5370U

/* RT2800USB temel MAC / BBP kayit adresleri */
#define RT2800_REG_MAC_CSR0    0x1000U
#define RT2800_REG_SYS_CTRL    0x1004U
#define RT2800_REG_MAC_ADDR0   0x1008U
#define RT2800_REG_MAC_ADDR1   0x100CU
#define RT2800_REG_RX_FILTR    0x1400U
#define RT2800_REG_BBP_CSR     0x101CU

static wifi_driver_t rt2800_drv;

static int rt2800_scan(void)
{
    return GOROS_ERR_UNSUPPORTED;
}

static int rt2800_connect(const char* ssid, const char* passphrase)
{
    GOROS_UNUSED(ssid);
    GOROS_UNUSED(passphrase);
    return GOROS_ERR_UNSUPPORTED;
}

static void rt2800_disconnect(void)
{
    rt2800_drv.connected_ssid[0] = '\0';
}

static void rt2800_poll(void)
{
    /* USB bulk IN transfer katmani eklendiginde 802.11 cerceveleri burada okunur */
}

int wifi_rt2800usb_initialize(void)
{
    const usb_controller_info_t* uhci = uhci_get_info();
    const usb_controller_info_t* xhci = xhci_get_info();
    int has_usb = ((uhci != NULL && uhci->present) || (xhci != NULL && xhci->present));

    if (!has_usb)
        return GOROS_ERR_NOT_FOUND;

    /* Mevcut USB yigini henuz VID/PID bazli bulk/control transferi saglamiyor.
     * Sadece baska bir PCI Wi-Fi karti yoksa kullaniciya durust bilgi verir. */
    uint32_t ports = ((uhci && uhci->present) ? uhci->connected_ports : 0) +
                     ((xhci && xhci->present) ? xhci->connected_ports : 0);
    if (ports == 0)
        return GOROS_ERR_NOT_FOUND;

    memset(&rt2800_drv, 0, sizeof(rt2800_drv));
    rt2800_drv.name = "Ralink RT5370/RT3070";
    rt2800_drv.vendor_id = RT2800_VENDOR_RALINK;
    rt2800_drv.device_id = RT2800_PID_RT5370;
    rt2800_drv.firmware_name = "rt2870.bin";
    rt2800_drv.state = WIFI_STATE_UNSUPPORTED_BUS;
    strncpy(rt2800_drv.status_text, "USB bulk transfer API needed",
            sizeof(rt2800_drv.status_text) - 1);
    rt2800_drv.scan = rt2800_scan;
    rt2800_drv.connect = rt2800_connect;
    rt2800_drv.disconnect = rt2800_disconnect;
    rt2800_drv.poll = rt2800_poll;

    log_info("WIFI: RT5370/RT3070 (rt2800usb) hazirlik kaydi yapildi; USB bulk transfer katmani gerekli");
    return GOROS_ERR_NOT_FOUND;
}
