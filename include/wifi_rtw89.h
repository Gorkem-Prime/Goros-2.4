#ifndef GOROS_WIFI_RTW89_H
#define GOROS_WIFI_RTW89_H

#include "types.h"

/* GOROS 2.4 - Realtek RTL8852BE (PCI 10EC:B852, Wi-Fi 6 / rtw89) Donanim Tanimlari
 * Linux rtw89 (AX MAC / rtw8852b / pci.c / fw.c) mimarisini referans alir.
 */

#define RTW89_VENDOR_ID                 0x10ECU
#define RTW89_DEV_8852BE                0xB852U
#define RTW89_MMIO_MAP_SIZE             0x10000ULL  /* 64 KiB */

/* Temel Sistem ve Guc Kayitlari (AX MAC) */
#define R_AX_SYS_ISO_CTRL               0x0000U
#define R_AX_SYS_FUNC_EN                0x0002U
#define R_AX_SYS_PW_CTRL                0x0004U
#define R_AX_SYS_CLK_CTRL               0x0008U
#define R_AX_SYS_CFG1                   0x00F0U
#define R_AX_SYS_CFG2                   0x00FCU
#define R_AX_PLATFORM_ENABLE            0x0088U
#define R_AX_WCPU_FW_CTRL               0x01E0U
#define R_AX_DMAC_FUNC_EN               0x8400U
#define R_AX_CMAC_FUNC_EN               0xC000U

/* WCPU / FWDL durum bitleri */
#define B_AX_WCPU_FWDL_EN               (1U << 0)
#define B_AX_FWDL_PATH_RDY              (1U << 1)
#define B_AX_H2C_PATH_RDY               (1U << 2)
#define B_AX_WCPU_FWDL_OK               (1U << 3)
#define B_AX_WCPU_FWDL_STATUS_MSK       0x000000F0U
#define B_AX_WCPU_FWDL_STATUS_SH        4U

/* SYS_FUNC_EN / PLATFORM_ENABLE bitleri */
#define B_AX_FEN_CPUEN                  (1U << 10)
#define B_AX_FEN_BBRSTB                 (1U << 0)
#define B_AX_FEN_BB_GLB_RSTN            (1U << 1)
#define B_AX_WLRFE_EN                   (1U << 0)
#define B_AX_MAC_FUNC_EN                (1U << 0)
#define B_AX_DMAC_FUNC_EN               (1U << 1)
#define B_AX_CMAC0_EN                   (1U << 0)
#define B_AX_PHY_INTF_EN                (1U << 1)
#define B_AX_SCH_EN                     (1U << 3)

/* PCIe Yapilandirma ve DMA Kayitlari */
#define R_AX_PCIE_INIT_CFG1             0x1000U
#define B_AX_TXHCI_EN                   (1U << 0)
#define B_AX_RXHCI_EN                   (1U << 1)
#define B_AX_PCIE_TXRST_KEEP_REG        (1U << 16)
#define B_AX_PCIE_RXRST_KEEP_REG        (1U << 17)

#define R_AX_TX_ADDRESS_INFO_MODE_SET   0x1020U
#define R_AX_PCIE_DMA_STOP1             0x1010U
#define R_AX_PCIE_DMA_STOP2             0x1310U
#define R_AX_HIMR0                      0x10A0U
#define R_AX_HISR0                      0x10A4U
#define R_AX_HIMR1                      0x10A8U
#define R_AX_HISR1                      0x10ACU

/* PCIe TXBD / RXBD Halka Adres ve Indeks Kayitlari (RTL8852B) */
#define R_AX_ACH0_TXBD_DESA_L           0x1110U
#define R_AX_ACH0_TXBD_DESA_H           0x1114U
#define R_AX_ACH0_TXBD_NUM              0x1140U
#define R_AX_ACH0_TXBD_IDX              0x1150U

#define R_AX_H2CQ_TXBD_DESA_L           0x1320U
#define R_AX_H2CQ_TXBD_DESA_H           0x1324U
#define R_AX_H2CQ_TXBD_NUM              0x1328U
#define R_AX_H2CQ_TXBD_IDX              0x132CU

#define R_AX_RXQ_RXBD_DESA_L            0x1120U
#define R_AX_RXQ_RXBD_DESA_H            0x1124U
#define R_AX_RXQ_RXBD_NUM               0x1144U
#define R_AX_RXQ_RXBD_IDX               0x1154U

#define R_AX_RPQ_RXBD_DESA_L            0x1128U
#define R_AX_RPQ_RXBD_DESA_H            0x112CU
#define R_AX_RPQ_RXBD_NUM               0x1148U
#define R_AX_RPQ_RXBD_IDX               0x1158U

/* DMA Halka Boyutlari */
#define RTW89_TXBD_NUM_ACH0             8U
#define RTW89_TXBD_NUM_H2C              8U
#define RTW89_RXBD_NUM_RXQ              16U
#define RTW89_RXBD_NUM_RPQ              16U

#define RTW89_TX_BUF_SIZE               2048U
#define RTW89_H2C_BUF_SIZE              2048U
#define RTW89_RX_BUF_SIZE               2560U
#define RTW89_RPQ_BUF_SIZE              1024U

#define RTW89_FWDL_CHUNK_SIZE           1984U
#define RTW89_FW_MAX_SIZE               (2U * 1024U * 1024U)
#define RTW89_POLL_BUDGET               32

/* TX/RX BD (Buffer Descriptor) Yapilari */
typedef struct GOROS_PACKED
{
    volatile uint32_t dword0;  /* [15:0]=length, [31]=ls */
    volatile uint32_t dword1;  /* [31:0]=phys_addr_lo */
    volatile uint32_t dword2;  /* [31:0]=phys_addr_hi */
} rtw89_txbd_t;

typedef struct GOROS_PACKED
{
    volatile uint32_t dword0;  /* [15:0]=buf_size */
    volatile uint32_t dword1;  /* [31:0]=phys_addr_lo */
    volatile uint32_t dword2;  /* [31:0]=phys_addr_hi */
} rtw89_rxbd_t;

/* TX/RX Descriptor (TXWD / RXD) */
#define RTW89_TXWD_BODY_LEN             24U
#define RTW89_RXD_SHORT_LEN             32U
#define RTW89_RXD_RPKT_TYPE_WIFI        0U
#define RTW89_RXD_RPKT_TYPE_C2H         1U
#define RTW89_RXD_RPKT_TYPE_PPDU        2U

typedef struct GOROS_PACKED
{
    uint32_t dword0;  /* [7:0]=pkt_offset, [15:8]=txpktsize, [31:24]=qsel */
    uint32_t dword1;
    uint32_t dword2;
    uint32_t dword3;
    uint32_t dword4;
    uint32_t dword5;
} rtw89_txwd_t;

typedef struct GOROS_PACKED
{
    uint32_t dword0;  /* [13:0]=pkt_size, [20:16]=shift, [27:24]=rpkt_type */
    uint32_t dword1;
    uint32_t dword2;
    uint32_t dword3;
    uint32_t dword4;
    uint32_t dword5;
    uint32_t dword6;
    uint32_t dword7;
} rtw89_rxd_t;

/* H2C (Host-to-Card) / C2H (Card-to-Host) Paket Basliklari */
#define RTW89_H2C_TYPE_FWDL             0x01U
#define RTW89_H2C_TYPE_CMD              0x02U

#define RTW89_H2C_CAT_MAC               0x01U
#define RTW89_H2C_CL_MAC_FW_OFLD        0x08U
#define RTW89_H2C_CL_MAC_ADDR_CAM       0x03U
#define RTW89_H2C_FUNC_SCAN_OFFLOAD     0x05U
#define RTW89_H2C_FUNC_SET_CH           0x07U
#define RTW89_H2C_FUNC_MAC_ID_ROLE      0x01U

#define RTW89_H2C_HDR_LEN               8U
#define RTW89_C2H_HDR_LEN               8U

typedef struct GOROS_PACKED
{
    uint32_t dword0;  /* [1:0]=type, [3:2]=cat, [9:4]=class, [15:10]=func, [31:16]=seq */
    uint32_t dword1;  /* [15:0]=total_len, [16]=rec_ack, [17]=done_ack */
} rtw89_h2c_hdr_t;

typedef struct GOROS_PACKED
{
    uint32_t dword0;  /* [3:0]=cat, [9:4]=class, [15:10]=func, [31:16]=len */
    uint32_t dword1;  /* [15:0]=seq */
} rtw89_c2h_hdr_t;

/* rtw89 Multi-Section Firmware Basligi (rtw8852b_fw.bin) */
#define RTW89_FW_HDR_SIZE               64U
#define RTW89_FW_SEC_HDR_SIZE           16U
#define RTW89_FW_SEC_TYPE_IMEM          0U
#define RTW89_FW_SEC_TYPE_DMEM          1U
#define RTW89_FW_SEC_TYPE_EMEM          2U

typedef struct GOROS_PACKED
{
    uint32_t fw_ver;
    uint32_t fw_subver;
    uint32_t fw_feature;
    uint32_t chip_id;
    uint8_t  fw_type;
    uint8_t  sec_num;
    uint16_t fw_len_units;
    uint32_t total_len;
    uint8_t  reserved[40];
} rtw89_fw_hdr_t;

typedef struct GOROS_PACKED
{
    uint32_t dladdr;
    uint32_t size;
    uint32_t type_and_flags;
    uint32_t checksum;
} rtw89_fw_sec_hdr_t;

/* rtw89 Cihaz Durum Yapisi */
typedef struct
{
    int          present;
    int          powered_on;
    int          dma_ready;
    int          fw_loaded;
    uint64_t     mmio_base;
    uint32_t     chip_cfg1;
    uint32_t     chip_cfg2;
    uint16_t     h2c_seq;
    uint32_t     h2c_tx_idx;
    uint32_t     ach0_tx_idx;
    uint32_t     rxq_idx;
    uint32_t     rpq_idx;
    uint32_t     c2h_events;
    uint32_t     rx_wifi_frames;
    uint32_t     fw_ver;
    uint32_t     fw_size;
    uint8_t      fw_sections;
} rtw89_state_t;

#endif /* GOROS_WIFI_RTW89_H */
