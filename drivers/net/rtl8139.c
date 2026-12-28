#include "kernel.h"
#include "net.h"

/* GOROS Realtek RTL8139 Ag Karti Surucusu (PCI 10EC:8139) */

#define RTL8139_VENDOR_ID    0x10ECU
#define RTL8139_DEVICE_ID    0x8139U

#define RTL_REG_IDR0         0x00
#define RTL_REG_TSD0         0x10
#define RTL_REG_TSAD0        0x20
#define RTL_REG_RBSTART      0x30
#define RTL_REG_CMD          0x37
#define RTL_REG_CAPR         0x38
#define RTL_REG_CBR          0x3A
#define RTL_REG_IMR          0x3C
#define RTL_REG_ISR          0x3E
#define RTL_REG_TCR          0x40
#define RTL_REG_RCR          0x44
#define RTL_REG_CONFIG1      0x52

#define RTL_CMD_RST          0x10U
#define RTL_CMD_RE           0x08U
#define RTL_CMD_TE           0x04U
#define RTL_CMD_BUFE         0x01U

#define RTL_ISR_ROK          0x0001U
#define RTL_ISR_TOK          0x0004U

#define RTL_RX_BUF_SIZE      (8192U + 16U + 1500U)
#define RTL_TX_BUF_SIZE      1536U
#define RTL_TX_SLOTS         4U

static int      rtl_present = 0;
static volatile int rtl_polling = 0;
static uint16_t rtl_io_base = 0;
static uint8_t  rtl_mac[NET_MAC_LEN];
static uint32_t rtl_rx_offset = 0;
static uint8_t  rtl_tx_cur = 0;

static uint8_t  rtl_rx_buffer[RTL_RX_BUF_SIZE] GOROS_ALIGNED(16);
static uint8_t  rtl_tx_buffers[RTL_TX_SLOTS][RTL_TX_BUF_SIZE] GOROS_ALIGNED(16);

static void rtl8139_irq_handler(interrupt_frame_t* frame)
{
    GOROS_UNUSED(frame);
    if (!rtl_present)
        return;

    uint16_t status = inw((uint16_t)(rtl_io_base + RTL_REG_ISR));
    if (status & (RTL_ISR_ROK | RTL_ISR_TOK))
        outw((uint16_t)(rtl_io_base + RTL_REG_ISR), status);

    if (status & RTL_ISR_ROK)
        rtl8139_poll();
}

int rtl8139_initialize(void)
{
    pci_device_t dev;
    if (pci_find_device(RTL8139_VENDOR_ID, RTL8139_DEVICE_ID, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint32_t raw_bar0 = pci_read32(dev.bus, dev.slot, dev.function, 0x10);
    if ((raw_bar0 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    rtl_io_base = (uint16_t)(raw_bar0 & ~0x3U);
    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    /* Guc acma (CONFIG1 = 0x00) */
    outb((uint16_t)(rtl_io_base + RTL_REG_CONFIG1), 0x00);

    /* Yazilimsal reset */
    outb((uint16_t)(rtl_io_base + RTL_REG_CMD), RTL_CMD_RST);
    for (uint32_t i = 0; i < 100000U; i++)
    {
        if ((inb((uint16_t)(rtl_io_base + RTL_REG_CMD)) & RTL_CMD_RST) == 0)
            break;
        cpu_relax();
    }

    /* MAC adresini oku */
    for (uint32_t i = 0; i < NET_MAC_LEN; i++)
        rtl_mac[i] = inb((uint16_t)(rtl_io_base + RTL_REG_IDR0 + i));

    memset(rtl_rx_buffer, 0, sizeof(rtl_rx_buffer));
    memset(rtl_tx_buffers, 0, sizeof(rtl_tx_buffers));
    rtl_rx_offset = 0;
    rtl_tx_cur = 0;

    /* RX buffer adresi (32-bit fiziksel adres) */
    outl((uint16_t)(rtl_io_base + RTL_REG_RBSTART), (uint32_t)(uintptr_t)rtl_rx_buffer);

    /* IMR: ROK + TOK */
    outw((uint16_t)(rtl_io_base + RTL_REG_IMR), (uint16_t)(RTL_ISR_ROK | RTL_ISR_TOK));

    /* RCR: broadcast + multicast + physical match + wrap (8K + 16) */
    outl((uint16_t)(rtl_io_base + RTL_REG_RCR), 0x0000008FU);

    /* RX ve TX etkinlestir */
    outb((uint16_t)(rtl_io_base + RTL_REG_CMD), (uint8_t)(RTL_CMD_RE | RTL_CMD_TE));

    uint8_t irq_line = pci_read8(dev.bus, dev.slot, dev.function, 0x3C);
    if (irq_line >= 3 && irq_line <= 11 && irq_line != 8)
        interrupts_register_handler((uint8_t)(IRQ_BASE_VECTOR + irq_line), rtl8139_irq_handler);

    rtl_present = 1;
    net_register_device("RTL8139", rtl_mac, rtl8139_send, rtl8139_poll);
    return GOROS_OK;
}

int rtl8139_is_present(void)
{
    return rtl_present;
}

int rtl8139_send(const void* frame, uint32_t length)
{
    if (!rtl_present || frame == NULL || length == 0 || length > RTL_TX_BUF_SIZE)
        return GOROS_ERR_INVALID;

    uint8_t slot = rtl_tx_cur;
    rtl_tx_cur = (uint8_t)((rtl_tx_cur + 1U) % RTL_TX_SLOTS);

    memcpy(rtl_tx_buffers[slot], frame, length);

    outl((uint16_t)(rtl_io_base + RTL_REG_TSAD0 + slot * 4U),
         (uint32_t)(uintptr_t)rtl_tx_buffers[slot]);
    outl((uint16_t)(rtl_io_base + RTL_REG_TSD0 + slot * 4U), length & 0x1FFFU);

    return GOROS_OK;
}

void rtl8139_poll(void)
{
    if (!rtl_present || rtl_polling)
        return;

    rtl_polling = 1;
    int budget = 32;
    while (budget-- > 0 && (inb((uint16_t)(rtl_io_base + RTL_REG_CMD)) & RTL_CMD_BUFE) == 0)
    {
        uint8_t* pkt = &rtl_rx_buffer[rtl_rx_offset];
        uint16_t status = *(const uint16_t*)pkt;
        uint16_t size   = *(const uint16_t*)(pkt + 2);

        if ((status & 0x0001U) == 0 || size < 14 || size > NET_FRAME_MAX + 4)
            break;

        uint32_t frame_len = (size > 4) ? (uint32_t)(size - 4) : 0;
        if (frame_len >= sizeof(eth_header_t))
            net_receive_frame(pkt + 4, frame_len);

        rtl_rx_offset = (rtl_rx_offset + size + 4U + 3U) & ~3U;
        rtl_rx_offset %= 8192U;

        outw((uint16_t)(rtl_io_base + RTL_REG_CAPR), (uint16_t)(rtl_rx_offset - 16U));
    }
    rtl_polling = 0;
}
