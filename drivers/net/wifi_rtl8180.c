#include "kernel.h"
#include "wifi.h"

/* GOROS 2.4 - Realtek RTL8180 / RTL8185 PCI 802.11b/g Wi-Fi Surucusu
 * PCI ID: 10EC:8180 (RTL8180L), 10EC:8185 (RTL8185)
 * Firmware gerektirmez; dogrudan register ve DMA descriptor halkasi ile calisir.
 */

#define RTL8180_VENDOR_ID    0x10ECU
#define RTL8180_DEV_8180     0x8180U
#define RTL8180_DEV_8185     0x8185U

#define RTL8180_REG_IDR0     0x00U
#define RTL8180_REG_RDSAR    0x20U
#define RTL8180_REG_CMD      0x37U
#define RTL8180_REG_IMR      0x3CU
#define RTL8180_REG_ISR      0x3EU
#define RTL8180_REG_TX_CONF  0x40U
#define RTL8180_REG_RX_CONF  0x44U
#define RTL8180_REG_CONFIG0  0x51U
#define RTL8180_REG_CONFIG1  0x52U
#define RTL8180_REG_MSR      0x58U
#define RTL8180_REG_CONFIG3  0x59U

#define RTL8180_CMD_RX_EN    0x08U
#define RTL8180_CMD_TX_EN    0x04U
#define RTL8180_CMD_RST      0x10U

#define RTL8180_RCR_AAP      (1U << 0)  /* Tum paketleri kabul (tarama/promisc) */
#define RTL8180_RCR_APM      (1U << 1)  /* Fiziksel adres eslesmesi */
#define RTL8180_RCR_AM       (1U << 2)  /* Multicast kabul */
#define RTL8180_RCR_AB       (1U << 3)  /* Broadcast kabul */
#define RTL8180_RCR_ACRC32   (1U << 5)
#define RTL8180_RCR_AMF      (1U << 27) /* Yonetim cerceveleri (Beacon/Probe) */
#define RTL8180_RCR_ADF      (1U << 29) /* Veri cerceveleri */

#define RTL8180_RX_RING_LEN  16U
#define RTL8180_RX_BUF_SIZE  2352U
#define RTL8180_DESC_OWN     (1U << 31)
#define RTL8180_DESC_EOR     (1U << 30)

typedef struct GOROS_PACKED
{
    volatile uint32_t flags;
    volatile uint32_t flags2;
    volatile uint32_t rx_buf;
    volatile uint32_t reserved;
} rtl8180_rx_desc_t;

static wifi_driver_t      rtl8180_drv;
static int                rtl8180_present = 0;
static uint16_t           rtl8180_io_base = 0;
static uint32_t           rtl8180_rx_cur = 0;
static volatile int       rtl8180_polling = 0;

static rtl8180_rx_desc_t  rtl8180_rx_ring[RTL8180_RX_RING_LEN] GOROS_ALIGNED(16);
static uint8_t            rtl8180_rx_bufs[RTL8180_RX_RING_LEN][RTL8180_RX_BUF_SIZE] GOROS_ALIGNED(16);

static int find_rtl8180(pci_device_t* out, uint16_t* out_dev_id)
{
    static const uint16_t ids[] = { RTL8180_DEV_8180, RTL8180_DEV_8185 };
    for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(ids); i++)
    {
        if (pci_find_device(RTL8180_VENDOR_ID, ids[i], out) != 0)
        {
            *out_dev_id = ids[i];
            return GOROS_OK;
        }
    }
    return GOROS_ERR_NOT_FOUND;
}

static void rtl8180_setup_rx_ring(void)
{
    memset(rtl8180_rx_ring, 0, sizeof(rtl8180_rx_ring));
    for (uint32_t i = 0; i < RTL8180_RX_RING_LEN; i++)
    {
        uint32_t flags = RTL8180_DESC_OWN | (RTL8180_RX_BUF_SIZE & 0x0FFFU);
        if (i == RTL8180_RX_RING_LEN - 1U)
            flags |= RTL8180_DESC_EOR;
        rtl8180_rx_ring[i].flags = flags;
        rtl8180_rx_ring[i].rx_buf = (uint32_t)(uintptr_t)rtl8180_rx_bufs[i];
    }
    rtl8180_rx_cur = 0;
    outl((uint16_t)(rtl8180_io_base + RTL8180_REG_RDSAR),
         (uint32_t)(uintptr_t)rtl8180_rx_ring);
}

static int rtl8180_scan(void)
{
    if (!rtl8180_present)
        return GOROS_ERR_NOT_FOUND;

    /* Yonetim cercevelerini (Beacon / Probe Resp) yakalamak icin RCR ac */
    uint32_t rcr = RTL8180_RCR_AAP | RTL8180_RCR_APM | RTL8180_RCR_AM |
                   RTL8180_RCR_AB | RTL8180_RCR_AMF | RTL8180_RCR_ADF;
    outl((uint16_t)(rtl8180_io_base + RTL8180_REG_RX_CONF), rcr);
    outb((uint16_t)(rtl8180_io_base + RTL8180_REG_CMD),
         (uint8_t)(RTL8180_CMD_RX_EN | RTL8180_CMD_TX_EN));

    rtl8180_drv.state = WIFI_STATE_SCANNING;
    strncpy(rtl8180_drv.status_text, "Scanning 802.11 beacons...",
            sizeof(rtl8180_drv.status_text) - 1);
    return GOROS_OK;
}

static int rtl8180_connect(const char* ssid, const char* passphrase)
{
    GOROS_UNUSED(passphrase);
    if (!rtl8180_present || ssid == NULL || ssid[0] == '\0')
        return GOROS_ERR_INVALID;

    /* 802.11 auth/association ve WPA2 4-way handshake sonraki asamada baglanir. */
    strncpy(rtl8180_drv.status_text, "802.11 auth/WPA2 pending",
            sizeof(rtl8180_drv.status_text) - 1);
    return GOROS_ERR_UNSUPPORTED;
}

static void rtl8180_disconnect(void)
{
    if (!rtl8180_present)
        return;
    rtl8180_drv.connected_ssid[0] = '\0';
    rtl8180_drv.state = WIFI_STATE_READY;
    strncpy(rtl8180_drv.status_text, "Ready",
            sizeof(rtl8180_drv.status_text) - 1);
}

static void rtl8180_poll(void)
{
    if (!rtl8180_present || rtl8180_polling)
        return;

    rtl8180_polling = 1;
    int budget = 16;
    while (budget-- > 0)
    {
        uint32_t idx = rtl8180_rx_cur;
        uint32_t flags = rtl8180_rx_ring[idx].flags;
        if (flags & RTL8180_DESC_OWN)
            break;

        uint32_t len = flags & 0x0FFFU;
        if (len >= sizeof(wifi_frame_hdr_t) + 4U && len <= RTL8180_RX_BUF_SIZE)
        {
            uint32_t payload_len = len - 4U; /* FCS dus */
            int8_t rssi = (int8_t)-65;
            wifi_parse_beacon(rtl8180_rx_bufs[idx], payload_len, rssi);
        }

        uint32_t refill = RTL8180_DESC_OWN | (RTL8180_RX_BUF_SIZE & 0x0FFFU);
        if (idx == RTL8180_RX_RING_LEN - 1U)
            refill |= RTL8180_DESC_EOR;
        rtl8180_rx_ring[idx].flags = refill;
        __asm__ volatile("" ::: "memory");

        rtl8180_rx_cur = (idx + 1U) % RTL8180_RX_RING_LEN;
    }
    rtl8180_polling = 0;
}

int wifi_rtl8180_initialize(void)
{
    pci_device_t dev;
    uint16_t dev_id = 0;
    if (find_rtl8180(&dev, &dev_id) != GOROS_OK)
        return GOROS_ERR_NOT_FOUND;

    uint32_t raw_bar0 = pci_read32(dev.bus, dev.slot, dev.function, 0x10);
    if ((raw_bar0 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    rtl8180_io_base = (uint16_t)(raw_bar0 & ~0x3U);
    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    /* Yazilimsal reset */
    outb((uint16_t)(rtl8180_io_base + RTL8180_REG_CMD), RTL8180_CMD_RST);
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if ((inb((uint16_t)(rtl8180_io_base + RTL8180_REG_CMD)) & RTL8180_CMD_RST) == 0)
            break;
        cpu_relax();
    }

    /* Kesmeleri kapat (polling modu) */
    outw((uint16_t)(rtl8180_io_base + RTL8180_REG_IMR), 0x0000U);
    outw((uint16_t)(rtl8180_io_base + RTL8180_REG_ISR), 0xFFFFU);

    memset(&rtl8180_drv, 0, sizeof(rtl8180_drv));
    rtl8180_drv.name = (dev_id == RTL8180_DEV_8185) ? "Realtek RTL8185" : "Realtek RTL8180";
    rtl8180_drv.vendor_id = RTL8180_VENDOR_ID;
    rtl8180_drv.device_id = dev_id;
    rtl8180_drv.firmware_name = NULL;
    for (uint32_t i = 0; i < NET_MAC_LEN; i++)
        rtl8180_drv.mac[i] = inb((uint16_t)(rtl8180_io_base + RTL8180_REG_IDR0 + i));

    rtl8180_setup_rx_ring();

    /* RX etkinlestir (Beacon / Probe / Data cerceveleri) */
    uint32_t rcr = RTL8180_RCR_APM | RTL8180_RCR_AM | RTL8180_RCR_AB |
                   RTL8180_RCR_AMF | RTL8180_RCR_ADF;
    outl((uint16_t)(rtl8180_io_base + RTL8180_REG_RX_CONF), rcr);
    outb((uint16_t)(rtl8180_io_base + RTL8180_REG_CMD),
         (uint8_t)(RTL8180_CMD_RX_EN | RTL8180_CMD_TX_EN));

    rtl8180_drv.state = WIFI_STATE_READY;
    strncpy(rtl8180_drv.status_text, "Ready (no firmware needed)",
            sizeof(rtl8180_drv.status_text) - 1);
    rtl8180_drv.scan = rtl8180_scan;
    rtl8180_drv.connect = rtl8180_connect;
    rtl8180_drv.disconnect = rtl8180_disconnect;
    rtl8180_drv.poll = rtl8180_poll;

    rtl8180_present = 1;
    wifi_register_driver(&rtl8180_drv);
    return GOROS_OK;
}
