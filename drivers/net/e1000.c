#include "kernel.h"
#include "net.h"

/* GOROS Intel PRO/1000 (E1000) Ag Karti Surucusu (PCI 8086:100E / 100F / 10D3) */

#define E1000_VENDOR_ID      0x8086U
#define E1000_DEV_82540EM    0x100EU
#define E1000_DEV_82545EM    0x100FU
#define E1000_DEV_82574L     0x10D3U

#define E1000_REG_CTRL       0x0000
#define E1000_REG_STATUS     0x0008
#define E1000_REG_ICR        0x00C0
#define E1000_REG_IMC        0x00D8
#define E1000_REG_IMS        0x00D0
#define E1000_REG_RCTL       0x0100
#define E1000_REG_TCTL       0x0400
#define E1000_REG_RDBAL      0x2800
#define E1000_REG_RDBAH      0x2804
#define E1000_REG_RDLEN      0x2808
#define E1000_REG_RDH        0x2810
#define E1000_REG_RDT        0x2818
#define E1000_REG_TDBAL      0x3800
#define E1000_REG_TDBAH      0x3804
#define E1000_REG_TDLEN      0x3808
#define E1000_REG_TDH        0x3810
#define E1000_REG_TDT        0x3818
#define E1000_REG_RAL0       0x5400
#define E1000_REG_RAH0       0x5404

#define E1000_CTRL_SLU       (1U << 6)
#define E1000_CTRL_RST       (1U << 26)
#define E1000_RCTL_EN        (1U << 1)
#define E1000_RCTL_BAM       (1U << 15)
#define E1000_RCTL_SECRC     (1U << 26)
#define E1000_TCTL_EN        (1U << 1)
#define E1000_TCTL_PSP       (1U << 3)

#define E1000_NUM_RX_DESC    16U
#define E1000_NUM_TX_DESC    8U
#define E1000_BUF_SIZE       2048U
#define E1000_POLL_BUDGET    32

typedef struct GOROS_PACKED
{
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct GOROS_PACKED
{
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} e1000_tx_desc_t;

static int      e1000_present = 0;
static volatile int e1000_polling = 0;
static uint64_t e1000_mmio = 0;
static uint8_t  e1000_mac[NET_MAC_LEN];
static uint32_t e1000_rx_cur = 0;
static uint32_t e1000_tx_cur = 0;

static volatile e1000_rx_desc_t rx_descs[E1000_NUM_RX_DESC] GOROS_ALIGNED(16);
static volatile e1000_tx_desc_t tx_descs[E1000_NUM_TX_DESC] GOROS_ALIGNED(16);
static uint8_t rx_bufs[E1000_NUM_RX_DESC][E1000_BUF_SIZE] GOROS_ALIGNED(16);
static uint8_t tx_bufs[E1000_NUM_TX_DESC][E1000_BUF_SIZE] GOROS_ALIGNED(16);

static uint32_t e1000_read(uint32_t reg)
{
    return *(volatile uint32_t*)(uintptr_t)(e1000_mmio + reg);
}

static void e1000_write(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t*)(uintptr_t)(e1000_mmio + reg) = val;
}

static int find_e1000(pci_device_t* out)
{
    static const uint16_t ids[] = { E1000_DEV_82540EM, E1000_DEV_82545EM, E1000_DEV_82574L };
    for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(ids); i++)
    {
        if (pci_find_device(E1000_VENDOR_ID, ids[i], out) != 0)
            return GOROS_OK;
    }
    return GOROS_ERR_NOT_FOUND;
}

int e1000_initialize(void)
{
    pci_device_t dev;
    if (find_e1000(&dev) != GOROS_OK)
        return GOROS_ERR_NOT_FOUND;

    uint64_t bar0 = pci_get_bar64(&dev, 0) & ~0xFULL;
    if (bar0 == 0 || bar0 >= 0x100000000ULL)
        return GOROS_ERR_IO;

    e1000_mmio = bar0;
    pci_enable_memory_space(&dev);
    pci_enable_bus_master(&dev);

    /* Ilk 128 KiB MMIO alanini VMM'ye esle */
    for (uint64_t off = 0; off < 0x20000ULL; off += PAGE_SIZE)
    {
        if (!vmm_is_mapped(e1000_mmio + off))
            vmm_map_page(e1000_mmio + off, e1000_mmio + off,
                         VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
    }

    /* Reset */
    e1000_write(E1000_REG_CTRL, e1000_read(E1000_REG_CTRL) | E1000_CTRL_RST);
    for (volatile uint32_t i = 0; i < 100000U; i++)
    {
        if ((e1000_read(E1000_REG_CTRL) & E1000_CTRL_RST) == 0)
            break;
        cpu_relax();
    }
    /* Tum E1000 kesmelerini kapat ve bekleyenleri temizle (polling modu) */
    e1000_write(E1000_REG_IMC, 0xFFFFFFFFU);
    (void)e1000_read(E1000_REG_ICR);
    e1000_write(E1000_REG_CTRL, e1000_read(E1000_REG_CTRL) | E1000_CTRL_SLU);

    /* MAC adresini RAL/RAH kayitlarindan oku */
    uint32_t ral = e1000_read(E1000_REG_RAL0);
    uint32_t rah = e1000_read(E1000_REG_RAH0);
    e1000_mac[0] = (uint8_t)(ral & 0xFFU);
    e1000_mac[1] = (uint8_t)((ral >> 8) & 0xFFU);
    e1000_mac[2] = (uint8_t)((ral >> 16) & 0xFFU);
    e1000_mac[3] = (uint8_t)((ral >> 24) & 0xFFU);
    e1000_mac[4] = (uint8_t)(rah & 0xFFU);
    e1000_mac[5] = (uint8_t)((rah >> 8) & 0xFFU);

    /* RX halkasi */
    memset((void*)rx_descs, 0, sizeof(rx_descs));
    for (uint32_t i = 0; i < E1000_NUM_RX_DESC; i++)
        rx_descs[i].addr = (uint64_t)(uintptr_t)rx_bufs[i];

    uint64_t rdbase = (uint64_t)(uintptr_t)rx_descs;
    e1000_write(E1000_REG_RDBAL, (uint32_t)(rdbase & 0xFFFFFFFFU));
    e1000_write(E1000_REG_RDBAH, (uint32_t)(rdbase >> 32));
    e1000_write(E1000_REG_RDLEN, (uint32_t)sizeof(rx_descs));
    e1000_write(E1000_REG_RDH, 0);
    e1000_write(E1000_REG_RDT, E1000_NUM_RX_DESC - 1U);
    e1000_write(E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC);

    /* TX halkasi */
    memset((void*)tx_descs, 0, sizeof(tx_descs));
    for (uint32_t i = 0; i < E1000_NUM_TX_DESC; i++)
    {
        tx_descs[i].addr = (uint64_t)(uintptr_t)tx_bufs[i];
        tx_descs[i].status = 1; /* DD */
    }

    uint64_t tdbase = (uint64_t)(uintptr_t)tx_descs;
    e1000_write(E1000_REG_TDBAL, (uint32_t)(tdbase & 0xFFFFFFFFU));
    e1000_write(E1000_REG_TDBAH, (uint32_t)(tdbase >> 32));
    e1000_write(E1000_REG_TDLEN, (uint32_t)sizeof(tx_descs));
    e1000_write(E1000_REG_TDH, 0);
    e1000_write(E1000_REG_TDT, 0);
    e1000_write(E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP | (15U << 4) | (64U << 12));

    e1000_rx_cur = 0;
    e1000_tx_cur = 0;
    e1000_present = 1;

    net_register_device("Intel E1000", e1000_mac, e1000_send, e1000_poll);
    return GOROS_OK;
}

int e1000_is_present(void)
{
    return e1000_present;
}

int e1000_send(const void* frame, uint32_t length)
{
    if (!e1000_present || frame == NULL || length == 0 || length > E1000_BUF_SIZE)
        return GOROS_ERR_INVALID;

    uint32_t cur = e1000_tx_cur;
    memcpy(tx_bufs[cur], frame, length);
    tx_descs[cur].length = (uint16_t)length;
    tx_descs[cur].cmd = 0x0B; /* EOP | IFCS | RS */
    tx_descs[cur].status = 0;
    __asm__ volatile("" ::: "memory");

    e1000_tx_cur = (cur + 1U) % E1000_NUM_TX_DESC;
    e1000_write(E1000_REG_TDT, e1000_tx_cur);
    return GOROS_OK;
}

void e1000_poll(void)
{
    if (!e1000_present || e1000_polling)
        return;

    e1000_polling = 1;
    int budget = E1000_POLL_BUDGET;
    while (budget-- > 0 && (rx_descs[e1000_rx_cur].status & 0x01U))
    {
        uint32_t old = e1000_rx_cur;
        uint8_t  status = rx_descs[old].status;
        uint8_t  errors = rx_descs[old].errors;
        uint32_t len = rx_descs[old].length;

        if ((status & 0x02U) && errors == 0 &&
            len >= sizeof(eth_header_t) && len <= E1000_BUF_SIZE)
        {
            static uint8_t frame_copy[E1000_BUF_SIZE];
            memcpy(frame_copy, rx_bufs[old], len);
            net_receive_frame(frame_copy, len);
        }

        rx_descs[old].status = 0;
        rx_descs[old].errors = 0;
        rx_descs[old].length = 0;
        __asm__ volatile("" ::: "memory");
        e1000_rx_cur = (old + 1U) % E1000_NUM_RX_DESC;
        e1000_write(E1000_REG_RDT, old);
    }
    e1000_polling = 0;
}
