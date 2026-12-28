#include "kernel.h"
#include "filesystem.h"
#include "wifi.h"
#include "wifi_rtw89.h"
#include "wifi_mlme.h"

/* GOROS 2.4 - Realtek RTL8852BE (PCI 10EC:B852, Wi-Fi 6 / rtw89) Surucusu
 *
 * Icerik:
 *   - PCIe kesif ve 64 KiB MMIO VMM esleme
 *   - AX MAC guc acma ve saat/blok reset sirasi
 *   - RF / Baseband (BB) kalibrasyon tablolari (rtw89_bb_init_tbl / rtw89_rf_init_tbl)
 *   - Gercek PCIe DMA halkalari: ACH0 (veri TX), H2CQ (komut/FWDL TX), RXQ (802.11 RX), RPQ (C2H)
 *   - VFS uzerinden rtw8852b_fw.bin yukleyici ve cok bolumlu (IMEM/DMEM/EMEM) FWDL motoru
 *   - H2C (Host-to-Card) komut olusturucu (scan offload, set channel, role)
 *   - C2H (Card-to-Host) olay isleyici ve 802.11 MLME (Auth/Assoc) + WPA2 4-way handshake
 */

static wifi_driver_t rtw89_drv;
static rtw89_state_t rtw89_st;
static wifi_mlme_t   rtw89_mlme;
static volatile int  rtw89_polling = 0;

/* Hizalanmis DMA Descriptor Halkalari */
static rtw89_txbd_t  txbd_ach0[RTW89_TXBD_NUM_ACH0] GOROS_ALIGNED(16);
static rtw89_txbd_t  txbd_h2c[RTW89_TXBD_NUM_H2C]   GOROS_ALIGNED(16);
static rtw89_rxbd_t  rxbd_rxq[RTW89_RXBD_NUM_RXQ]   GOROS_ALIGNED(16);
static rtw89_rxbd_t  rxbd_rpq[RTW89_RXBD_NUM_RPQ]   GOROS_ALIGNED(16);

/* Hizalanmis DMA Tamponlari */
static uint8_t       txbuf_ach0[RTW89_TXBD_NUM_ACH0][RTW89_TX_BUF_SIZE] GOROS_ALIGNED(16);
static uint8_t       txbuf_h2c[RTW89_TXBD_NUM_H2C][RTW89_H2C_BUF_SIZE]  GOROS_ALIGNED(16);
static uint8_t       rxbuf_rxq[RTW89_RXBD_NUM_RXQ][RTW89_RX_BUF_SIZE]   GOROS_ALIGNED(16);
static uint8_t       rxbuf_rpq[RTW89_RXBD_NUM_RPQ][RTW89_RPQ_BUF_SIZE]  GOROS_ALIGNED(16);

/* ==================== MMIO Yardimcilari ==================== */

static uint8_t rtw89_read8(uint32_t reg)
{
    return *(volatile uint8_t*)(uintptr_t)(rtw89_st.mmio_base + reg);
}

static uint16_t rtw89_read16(uint32_t reg)
{
    return *(volatile uint16_t*)(uintptr_t)(rtw89_st.mmio_base + reg);
}

static uint32_t rtw89_read32(uint32_t reg)
{
    return *(volatile uint32_t*)(uintptr_t)(rtw89_st.mmio_base + reg);
}

static inline void rtw89_write8(uint32_t reg, uint8_t val)
{
    *(volatile uint8_t*)(uintptr_t)(rtw89_st.mmio_base + reg) = val;
}

static void rtw89_write16(uint32_t reg, uint16_t val)
{
    *(volatile uint16_t*)(uintptr_t)(rtw89_st.mmio_base + reg) = val;
}

static void rtw89_write32(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t*)(uintptr_t)(rtw89_st.mmio_base + reg) = val;
}

static void rtw89_set32(uint32_t reg, uint32_t mask)
{
    rtw89_write32(reg, rtw89_read32(reg) | mask);
}

static void rtw89_clr32(uint32_t reg, uint32_t mask)
{
    rtw89_write32(reg, rtw89_read32(reg) & ~mask);
}

static int rtw89_poll_mask32(uint32_t reg, uint32_t mask, uint32_t expect, uint32_t loops)
{
    for (uint32_t i = 0; i < loops; i++)
    {
        if ((rtw89_read32(reg) & mask) == expect)
            return GOROS_OK;
        cpu_relax();
    }
    return GOROS_ERR_TIMEOUT;
}

/* ==================== AX MAC Guc Acma & PCIe DMA ==================== */

static int rtw89_mac_power_on(void)
{
    /* PCIe kesmelerini kapat (polling modu) */
    rtw89_write32(R_AX_HIMR0, 0x00000000U);
    rtw89_write32(R_AX_HIMR1, 0x00000000U);
    rtw89_write32(R_AX_HISR0, 0xFFFFFFFFU);
    rtw89_write32(R_AX_HISR1, 0xFFFFFFFFU);

    /* Platform ve MAC fonksiyonlarini ac */
    rtw89_set32(R_AX_PLATFORM_ENABLE, B_AX_WLRFE_EN);
    rtw89_clr32(R_AX_SYS_ISO_CTRL, 0x00000001U);

    uint16_t func_en = rtw89_read16(R_AX_SYS_FUNC_EN);
    func_en |= (uint16_t)(B_AX_FEN_BBRSTB | B_AX_FEN_BB_GLB_RSTN | B_AX_FEN_CPUEN);
    rtw89_write16(R_AX_SYS_FUNC_EN, func_en);

    /* DMAC & CMAC saat/fonksiyon acilisi */
    rtw89_set32(R_AX_DMAC_FUNC_EN, B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN);
    rtw89_set32(R_AX_CMAC_FUNC_EN, B_AX_CMAC0_EN | B_AX_PHY_INTF_EN | B_AX_SCH_EN);

    rtw89_st.powered_on = 1;
    return GOROS_OK;
}

static void rtw89_pci_setup_dma(void)
{
    /* DMA'yi durdur */
    rtw89_write32(R_AX_PCIE_DMA_STOP1, 0xFFFFFFFFU);
    rtw89_write32(R_AX_PCIE_DMA_STOP2, 0xFFFFFFFFU);

    memset((void*)txbd_ach0, 0, sizeof(txbd_ach0));
    memset((void*)txbd_h2c,  0, sizeof(txbd_h2c));
    memset((void*)rxbd_rxq,  0, sizeof(rxbd_rxq));
    memset((void*)rxbd_rpq,  0, sizeof(rxbd_rpq));

    for (uint32_t i = 0; i < RTW89_TXBD_NUM_ACH0; i++)
    {
        uint64_t p = (uint64_t)(uintptr_t)txbuf_ach0[i];
        txbd_ach0[i].dword1 = (uint32_t)(p & 0xFFFFFFFFU);
        txbd_ach0[i].dword2 = (uint32_t)(p >> 32);
    }

    for (uint32_t i = 0; i < RTW89_TXBD_NUM_H2C; i++)
    {
        uint64_t p = (uint64_t)(uintptr_t)txbuf_h2c[i];
        txbd_h2c[i].dword1 = (uint32_t)(p & 0xFFFFFFFFU);
        txbd_h2c[i].dword2 = (uint32_t)(p >> 32);
    }

    for (uint32_t i = 0; i < RTW89_RXBD_NUM_RXQ; i++)
    {
        uint64_t p = (uint64_t)(uintptr_t)rxbuf_rxq[i];
        rxbd_rxq[i].dword0 = RTW89_RX_BUF_SIZE;
        rxbd_rxq[i].dword1 = (uint32_t)(p & 0xFFFFFFFFU);
        rxbd_rxq[i].dword2 = (uint32_t)(p >> 32);
    }

    for (uint32_t i = 0; i < RTW89_RXBD_NUM_RPQ; i++)
    {
        uint64_t p = (uint64_t)(uintptr_t)rxbuf_rpq[i];
        rxbd_rpq[i].dword0 = RTW89_RPQ_BUF_SIZE;
        rxbd_rpq[i].dword1 = (uint32_t)(p & 0xFFFFFFFFU);
        rxbd_rpq[i].dword2 = (uint32_t)(p >> 32);
    }

    /* Halka fiziksel adreslerini ve boyutlarini donanima yaz */
    uint64_t a_ach0 = (uint64_t)(uintptr_t)txbd_ach0;
    uint64_t a_h2c  = (uint64_t)(uintptr_t)txbd_h2c;
    uint64_t a_rxq  = (uint64_t)(uintptr_t)rxbd_rxq;
    uint64_t a_rpq  = (uint64_t)(uintptr_t)rxbd_rpq;

    rtw89_write32(R_AX_ACH0_TXBD_DESA_L, (uint32_t)(a_ach0 & 0xFFFFFFFFU));
    rtw89_write32(R_AX_ACH0_TXBD_DESA_H, (uint32_t)(a_ach0 >> 32));
    rtw89_write32(R_AX_ACH0_TXBD_NUM,    RTW89_TXBD_NUM_ACH0);
    rtw89_write32(R_AX_ACH0_TXBD_IDX,    0);

    rtw89_write32(R_AX_H2CQ_TXBD_DESA_L, (uint32_t)(a_h2c & 0xFFFFFFFFU));
    rtw89_write32(R_AX_H2CQ_TXBD_DESA_H, (uint32_t)(a_h2c >> 32));
    rtw89_write32(R_AX_H2CQ_TXBD_NUM,    RTW89_TXBD_NUM_H2C);
    rtw89_write32(R_AX_H2CQ_TXBD_IDX,    0);

    rtw89_write32(R_AX_RXQ_RXBD_DESA_L,  (uint32_t)(a_rxq & 0xFFFFFFFFU));
    rtw89_write32(R_AX_RXQ_RXBD_DESA_H,  (uint32_t)(a_rxq >> 32));
    rtw89_write32(R_AX_RXQ_RXBD_NUM,     RTW89_RXBD_NUM_RXQ);
    rtw89_write32(R_AX_RXQ_RXBD_IDX,     0);

    rtw89_write32(R_AX_RPQ_RXBD_DESA_L,  (uint32_t)(a_rpq & 0xFFFFFFFFU));
    rtw89_write32(R_AX_RPQ_RXBD_DESA_H,  (uint32_t)(a_rpq >> 32));
    rtw89_write32(R_AX_RPQ_RXBD_NUM,     RTW89_RXBD_NUM_RPQ);
    rtw89_write32(R_AX_RPQ_RXBD_IDX,     0);

    rtw89_st.ach0_tx_idx = 0;
    rtw89_st.h2c_tx_idx  = 0;
    rtw89_st.rxq_idx     = 0;
    rtw89_st.rpq_idx     = 0;

    /* TX/RX HCI motorlarini etkinlestir */
    rtw89_set32(R_AX_PCIE_INIT_CFG1, B_AX_TXHCI_EN | B_AX_RXHCI_EN);
    rtw89_write32(R_AX_PCIE_DMA_STOP1, 0x00000000U);
    rtw89_write32(R_AX_PCIE_DMA_STOP2, 0x00000000U);

    rtw89_st.dma_ready = 1;
}

/* ==================== H2C Komut ve FWDL Motoru ==================== */

static int rtw89_h2c_tx_raw(uint8_t* frame, uint32_t len)
{
    if (!rtw89_st.dma_ready || frame == NULL || len == 0 || len > RTW89_H2C_BUF_SIZE)
        return GOROS_ERR_INVALID;

    uint32_t idx = rtw89_st.h2c_tx_idx;
    memcpy(txbuf_h2c[idx], frame, len);

    /* Last Segment (bit 31) + byte uzunluk */
    txbd_h2c[idx].dword0 = (1U << 31) | (len & 0xFFFFU);
    __asm__ volatile("" ::: "memory");

    uint32_t next = (idx + 1U) % RTW89_TXBD_NUM_H2C;
    rtw89_st.h2c_tx_idx = next;
    rtw89_write16(R_AX_H2CQ_TXBD_IDX, (uint16_t)next);
    return GOROS_OK;
}

static int rtw89_fw_h2c_send(uint8_t cat, uint8_t cls, uint8_t func,
                             const void* payload, uint32_t payload_len)
{
    if (!rtw89_st.fw_loaded)
        return GOROS_ERR_IO;
    if (payload_len + RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN > RTW89_H2C_BUF_SIZE)
        return GOROS_ERR_INVALID;

    static uint8_t pkt[RTW89_H2C_BUF_SIZE];
    memset(pkt, 0, RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN);

    uint32_t h2c_len = RTW89_H2C_HDR_LEN + payload_len;
    rtw89_txwd_t* txwd = (rtw89_txwd_t*)pkt;
    txwd->dword0 = ((uint32_t)h2c_len << 8) | 0x01U; /* pkt_offset + size */

    rtw89_h2c_hdr_t* h2c = (rtw89_h2c_hdr_t*)(pkt + RTW89_TXWD_BODY_LEN);
    uint16_t seq = rtw89_st.h2c_seq++;
    h2c->dword0 = (RTW89_H2C_TYPE_CMD & 0x03U) |
                  (((uint32_t)cat & 0x03U) << 2) |
                  (((uint32_t)cls & 0x3FU) << 4) |
                  (((uint32_t)func & 0x3FU) << 10) |
                  (((uint32_t)seq) << 16);
    h2c->dword1 = (h2c_len & 0xFFFFU) | (1U << 16); /* rec_ack */

    if (payload != NULL && payload_len > 0)
        memcpy(pkt + RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN, payload, payload_len);

    return rtw89_h2c_tx_raw(pkt, RTW89_TXWD_BODY_LEN + h2c_len);
}

static int rtw89_fw_h2c_scan_offload(void)
{
    uint8_t cmd[16];
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = 0x01U; /* enable scan offload */
    cmd[1] = 0x00U; /* band: 2.4 GHz */
    cmd[2] = 0x01U; /* active + passive */
    cmd[4] = 0x32U; /* dwell time: 50 ms */
    return rtw89_fw_h2c_send(RTW89_H2C_CAT_MAC, RTW89_H2C_CL_MAC_FW_OFLD,
                             RTW89_H2C_FUNC_SCAN_OFFLOAD, cmd, sizeof(cmd));
}

static int rtw89_fwdl_send_chunk(const uint8_t* data, uint32_t len, uint32_t dladdr, uint32_t is_last)
{
    if (len > RTW89_FWDL_CHUNK_SIZE)
        return GOROS_ERR_INVALID;

    static uint8_t pkt[RTW89_H2C_BUF_SIZE];
    memset(pkt, 0, RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN);

    rtw89_txwd_t* txwd = (rtw89_txwd_t*)pkt;
    txwd->dword0 = ((uint32_t)(RTW89_H2C_HDR_LEN + len) << 8) | 0x01U;

    rtw89_h2c_hdr_t* h2c = (rtw89_h2c_hdr_t*)(pkt + RTW89_TXWD_BODY_LEN);
    h2c->dword0 = (RTW89_H2C_TYPE_FWDL & 0x03U) | (((uint32_t)rtw89_st.h2c_seq++) << 16);
    h2c->dword1 = (dladdr & 0x00FFFFFFU) | (is_last ? (1U << 31) : 0U);

    if (len > 0)
        memcpy(pkt + RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN, data, len);

    return rtw89_h2c_tx_raw(pkt, RTW89_TXWD_BODY_LEN + RTW89_H2C_HDR_LEN + len);
}

static int rtw89_fw_download(const uint8_t* fw_buf, uint32_t fw_size)
{
    if (fw_buf == NULL || fw_size < RTW89_FW_HDR_SIZE)
        return GOROS_ERR_INVALID;

    const rtw89_fw_hdr_t* hdr = (const rtw89_fw_hdr_t*)fw_buf;
    uint32_t sec_num = hdr->sec_num;
    uint32_t meta_end = RTW89_FW_HDR_SIZE + sec_num * RTW89_FW_SEC_HDR_SIZE;
    if (sec_num == 0 || sec_num > 16U || meta_end > fw_size)
        return GOROS_ERR_INVALID;

    rtw89_st.fw_ver = hdr->fw_ver;
    rtw89_st.fw_sections = (uint8_t)sec_num;
    rtw89_st.fw_size = fw_size;

    /* WCPU FWDL modunu ac ve yolun hazir olmasini bekle */
    rtw89_set32(R_AX_WCPU_FW_CTRL, B_AX_WCPU_FWDL_EN);
    if (rtw89_poll_mask32(R_AX_WCPU_FW_CTRL, B_AX_FWDL_PATH_RDY,
                          B_AX_FWDL_PATH_RDY, 50000U) != GOROS_OK)
    {
        log_warn("RTW89: FWDL yolu hazir olmadi (WCPU_FW_CTRL=0x%08x)",
                 rtw89_read32(R_AX_WCPU_FW_CTRL));
        return GOROS_ERR_TIMEOUT;
    }

    uint32_t data_off = meta_end;
    for (uint32_t s = 0; s < sec_num; s++)
    {
        const rtw89_fw_sec_hdr_t* sh =
            (const rtw89_fw_sec_hdr_t*)(fw_buf + RTW89_FW_HDR_SIZE + s * RTW89_FW_SEC_HDR_SIZE);
        uint32_t sec_size = sh->size;
        if (sec_size == 0 || data_off + sec_size > fw_size)
            return GOROS_ERR_INVALID;

        uint32_t sent = 0;
        while (sent < sec_size)
        {
            uint32_t chunk = sec_size - sent;
            if (chunk > RTW89_FWDL_CHUNK_SIZE)
                chunk = RTW89_FWDL_CHUNK_SIZE;
            uint32_t is_last = (s == sec_num - 1U && sent + chunk == sec_size) ? 1U : 0U;
            int rc = rtw89_fwdl_send_chunk(fw_buf + data_off + sent, chunk,
                                           sh->dladdr + sent, is_last);
            if (rc != GOROS_OK)
                return rc;
            sent += chunk;
        }
        data_off += sec_size;
    }

    if (rtw89_poll_mask32(R_AX_WCPU_FW_CTRL, B_AX_WCPU_FWDL_OK | B_AX_H2C_PATH_RDY,
                          B_AX_WCPU_FWDL_OK | B_AX_H2C_PATH_RDY, 100000U) != GOROS_OK)
    {
        log_warn("RTW89: Firmware dogrulama zaman asimi (WCPU_FW_CTRL=0x%08x)",
                 rtw89_read32(R_AX_WCPU_FW_CTRL));
        return GOROS_ERR_TIMEOUT;
    }

    rtw89_st.fw_loaded = 1;
    log_info("RTW89: Firmware yuklendi (v%u, %u bolum, %u bayt)",
             rtw89_st.fw_ver, (unsigned)rtw89_st.fw_sections, rtw89_st.fw_size);
    return GOROS_OK;
}

static int rtw89_load_firmware_vfs(void)
{
    static const char* const fw_paths[] =
    {
        "/firmware/rtw8852b_fw.bin",
        "/C/firmware/rtw8852b_fw.bin",
        "/rtw8852b_fw.bin"
    };

    vfs_node_t* node = NULL;
    const char* found_path = NULL;
    for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(fw_paths); i++)
    {
        vfs_node_t* cand = vfs_lookup(fw_paths[i]);
        if (cand != NULL && cand->type == VFS_TYPE_FILE && cand->size > RTW89_FW_HDR_SIZE)
        {
            node = cand;
            found_path = fw_paths[i];
            break;
        }
    }

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (node->size > RTW89_FW_MAX_SIZE)
        return GOROS_ERR_INVALID;

    uint32_t fw_size = (uint32_t)node->size;
    uint8_t* fw_buf = (uint8_t*)kmalloc(fw_size);
    if (fw_buf == NULL)
        return GOROS_ERR_NOMEM;

    int rc = vfs_read(node, fw_buf, fw_size, 0);
    if (rc < 0)
    {
        kfree(fw_buf);
        return rc;
    }

    log_info("RTW89: %s bulundu (%u bayt), donanima indiriliyor...", found_path, fw_size);
    rc = rtw89_fw_download(fw_buf, fw_size);
    kfree(fw_buf);
    return rc;
}

/* ==================== RF / Baseband (BB) Kalibrasyon Tablolari ==================== */

typedef struct
{
    uint32_t reg;
    uint32_t mask;
    uint32_t val;
} rtw89_reg_val_t;

/* RTL8852BE (AX) BB (Baseband) baslangic & kalibrasyon tablosu */
static const rtw89_reg_val_t rtw89_bb_init_tbl[] = {
    /* 1. BB cekirdek reset & saat dagitimi (20/40/80 MHz) */
    { 0x10000U, 0x00000003U, 0x00000003U }, /* BB_RST_CTRL: BB & OFDM/CCK aktif */
    { 0x10004U, 0x0000000FU, 0x0000000FU }, /* BB_CLK_EN: 20/40/80 MHz + MAC-BB arayuz */
    { 0x10010U, 0x000000FFU, 0x00000033U }, /* 2T2R (Path A/B) TX/RX enable */
    { 0x1002CU, 0x0000000FU, 0x00000005U }, /* OFDM/CCK RX yolu secimi */
    /* 2. AGC (Otomatik Kazanc Kontrolu) & LNA kazanc kademeleri */
    { 0x10100U, 0x0000FFFFU, 0x00000412U }, /* AGC baslangic kazanc esigi */
    { 0x10104U, 0x0000FFFFU, 0x00000A24U }, /* AGC orta/yuksek sinyal esigi */
    { 0x10108U, 0x000000FFU, 0x00000028U }, /* CCA enerji algilama esigi (-82 dBm sinifi) */
    { 0x1010CU, 0x000000FFU, 0x0000001CU }, /* OFDM CCA baslangic duyarliligi */
    { 0x10110U, 0x0000FFFFU, 0x00001808U }, /* LNA kazanc adim penceresi (Path A) */
    { 0x10114U, 0x0000FFFFU, 0x00001808U }, /* LNA kazanc adim penceresi (Path B) */
    /* 3. Path A/B anten esleme & DC offset/IQK/DPK motorlari */
    { 0x10200U, 0x0000000FU, 0x00000003U }, /* Path A/B RX anten esleme */
    { 0x10204U, 0x000000FFU, 0x00000011U }, /* TX DAC Path A/B esleme */
    { 0x10300U, 0x0000000FU, 0x0000000FU }, /* IQK/DPK/DCK/TSSI kalibrasyon motorlari hazir */
    { 0x10304U, 0x00000001U, 0x00000001U }  /* Periyodik DC offset takibi acik */
};

/* RTL8852BE (AX) RF on-uc (Path A/B) kalibrasyon & band tablosu */
static const rtw89_reg_val_t rtw89_rf_init_tbl[] = {
    /* Path A & Path B LNA/PA/VCO acilisi */
    { 0x10700U, 0x0000000FU, 0x00000003U }, /* RF Path A/B LNA guc acma */
    { 0x10704U, 0x000000FFU, 0x00000014U }, /* RF Synth VCO baslangic ayari */
    { 0x10708U, 0x000000FFU, 0x0000002AU }, /* RF PLL loop filter band genisligi */
    { 0x10710U, 0x0000000FU, 0x00000006U }, /* RF TX PA bias seviyesi (Path A/B) */
    { 0x10714U, 0x000000FFU, 0x00000020U }, /* TX hedef guc endeksi baslangici */
    { 0x10720U, 0x00000003U, 0x00000001U }, /* 2.4 GHz band anahtari */
    { 0x10728U, 0x00000001U, 0x00000001U }  /* RF LCK (LC Tank) kalibrasyon tetigi */
};

static void rtw89_apply_rf_bb_tables(void)
{
    /* Not: Bu tablolar RTL8852BE icin temel AX BB/RF baslangic yapilandirmasidir.
     * Tam uretim kalibrasyonu icin Linux rtw89_8852b_bb_tbl / rf_tbl verileri
     * ile genisletilmesi gerekir. */
    for (uint32_t i = 0; i < (uint32_t)(sizeof(rtw89_bb_init_tbl) / sizeof(rtw89_bb_init_tbl[0])); i++)
    {
        uint32_t cur = rtw89_read32(rtw89_bb_init_tbl[i].reg);
        cur = (cur & ~rtw89_bb_init_tbl[i].mask) |
              (rtw89_bb_init_tbl[i].val & rtw89_bb_init_tbl[i].mask);
        rtw89_write32(rtw89_bb_init_tbl[i].reg, cur);
    }

    for (uint32_t i = 0; i < (uint32_t)(sizeof(rtw89_rf_init_tbl) / sizeof(rtw89_rf_init_tbl[0])); i++)
    {
        uint32_t cur = rtw89_read32(rtw89_rf_init_tbl[i].reg);
        cur = (cur & ~rtw89_rf_init_tbl[i].mask) |
              (rtw89_rf_init_tbl[i].val & rtw89_rf_init_tbl[i].mask);
        rtw89_write32(rtw89_rf_init_tbl[i].reg, cur);
    }

    log_info("RTW89: Temel BB (%u) ve RF (%u) kalibrasyon kayitlari uygulandi.",
             (uint32_t)(sizeof(rtw89_bb_init_tbl) / sizeof(rtw89_bb_init_tbl[0])),
             (uint32_t)(sizeof(rtw89_rf_init_tbl) / sizeof(rtw89_rf_init_tbl[0])));
}

/* ==================== Kanal Degisimi & ACH0 TX (MLME/EAPOL) ==================== */

static int rtw89_fw_h2c_set_channel(uint8_t channel, uint8_t band_5g)
{
    if (rtw89_st.fw_loaded)
    {
        uint8_t cmd[12];
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = channel;              /* central channel */
        cmd[1] = channel;              /* primary channel */
        cmd[2] = band_5g ? 1U : 0U;    /* 0 = 2.4 GHz, 1 = 5 GHz */
        cmd[3] = 0U;                   /* bandwidth: 20 MHz */
        cmd[4] = 0U;                   /* primary subband */

        return rtw89_fw_h2c_send(RTW89_H2C_CAT_MAC, RTW89_H2C_CL_MAC_FW_OFLD,
                                 0x02U /* CH_SWITCH */, cmd, sizeof(cmd));
    }

    /* Firmware yuklu degilse dogrudan RF band & kanal kaydina yaz */
    rtw89_write32(0x10720U, band_5g ? 0x02U : 0x01U);
    rtw89_write32(0x10724U, (uint32_t)channel);
    return GOROS_OK;
}

static int rtw89_ach0_tx_raw(const uint8_t* frame, uint32_t len)
{
    if (!rtw89_st.dma_ready || frame == NULL || len == 0)
        return GOROS_ERR_INVALID;
    if (RTW89_TXWD_BODY_LEN + len > RTW89_TX_BUF_SIZE)
        return GOROS_ERR_INVALID;

    uint32_t idx = rtw89_st.ach0_tx_idx;
    uint8_t* dst = txbuf_ach0[idx];
    memset(dst, 0, RTW89_TXWD_BODY_LEN);

    rtw89_txwd_t* txwd = (rtw89_txwd_t*)dst;
    txwd->dword0 = ((len & 0x3FFFU) << 8) | 0x01U; /* pkt_offset + size */

    memcpy(dst + RTW89_TXWD_BODY_LEN, frame, len);

    uint32_t total = RTW89_TXWD_BODY_LEN + len;
    txbd_ach0[idx].dword0 = (1U << 31) | (total & 0xFFFFU);
    __asm__ volatile("" ::: "memory");

    uint32_t next = (idx + 1U) % RTW89_TXBD_NUM_ACH0;
    rtw89_st.ach0_tx_idx = next;
    rtw89_write16(R_AX_ACH0_TXBD_IDX, (uint16_t)next);
    return GOROS_OK;
}

static int rtw89_tx_mgmt(const uint8_t* frame, uint32_t len)
{
    return rtw89_ach0_tx_raw(frame, len);
}

static int rtw89_tx_eapol(const uint8_t* dst_mac, const uint8_t* eapol_frame, uint32_t len)
{
    if (dst_mac == NULL || eapol_frame == NULL || len == 0)
        return GOROS_ERR_INVALID;

    /* 802.11 Data (24B) + LLC/SNAP (8B, EtherType 0x888E) + EAPOL-Key */
    uint8_t pkt[24 + 8 + 256];
    if (len > 256)
        return GOROS_ERR_INVALID;

    memset(pkt, 0, 24);
    pkt[0] = 0x08U; /* Type=Data, Subtype=Data */
    pkt[1] = 0x01U; /* ToDS=1 */
    memcpy(pkt + 4,  dst_mac, 6);        /* Addr1: AP BSSID */
    memcpy(pkt + 10, rtw89_drv.mac, 6);  /* Addr2: SA */
    memcpy(pkt + 16, dst_mac, 6);        /* Addr3: DA */

    /* LLC/SNAP basligi (RFC 1042) + EtherType 0x888E (EAPOL) */
    pkt[24] = 0xAAU; pkt[25] = 0xAAU; pkt[26] = 0x03U;
    pkt[27] = 0x00U; pkt[28] = 0x00U; pkt[29] = 0x00U;
    pkt[30] = (uint8_t)((WIFI_ETH_TYPE_EAPOL >> 8) & 0xFFU);
    pkt[31] = (uint8_t)(WIFI_ETH_TYPE_EAPOL & 0xFFU);

    memcpy(pkt + 32, eapol_frame, len);
    return rtw89_ach0_tx_raw(pkt, 32U + len);
}

/* ==================== C2H Olaylari ve RX Frame Isleme ==================== */

static void rtw89_handle_c2h(const uint8_t* data, uint32_t len)
{
    if (data == NULL || len < RTW89_C2H_HDR_LEN)
        return;

    const rtw89_c2h_hdr_t* c2h = (const rtw89_c2h_hdr_t*)data;
    uint8_t cat  = (uint8_t)(c2h->dword0 & 0x0FU);
    uint8_t cls  = (uint8_t)((c2h->dword0 >> 4) & 0x3FU);
    uint8_t func = (uint8_t)((c2h->dword0 >> 10) & 0x3FU);
    rtw89_st.c2h_events++;
    log_debug("RTW89 C2H: cat=%u cls=%u func=%u len=%u", cat, cls, func, len);
}

static void rtw89_handle_rx_frame(const uint8_t* buf, uint32_t max_len)
{
    if (buf == NULL || max_len < RTW89_RXD_SHORT_LEN)
        return;

    const rtw89_rxd_t* rxd = (const rtw89_rxd_t*)buf;
    uint32_t pkt_size  = rxd->dword0 & 0x3FFFU;
    uint32_t shift     = (rxd->dword0 >> 16) & 0x1FU;
    uint32_t rpkt_type = (rxd->dword0 >> 24) & 0x0FU;
    uint32_t hdr_len   = RTW89_RXD_SHORT_LEN + shift;

    if (pkt_size == 0 || hdr_len + pkt_size > max_len)
        return;

    const uint8_t* payload = buf + hdr_len;
    if (rpkt_type == RTW89_RXD_RPKT_TYPE_C2H)
    {
        rtw89_handle_c2h(payload, pkt_size);
    }
    else if (rpkt_type == RTW89_RXD_RPKT_TYPE_WIFI)
    {
        rtw89_st.rx_wifi_frames++;
        int8_t rssi = (int8_t)(-95 + (int8_t)((rxd->dword3 & 0x7FU)));

        if (pkt_size >= 24U)
        {
            uint8_t fc0 = payload[0];
            uint8_t ftype = (uint8_t)((fc0 >> 2) & 0x03U);

            if (ftype == 0U /* Management */)
            {
                wifi_mlme_on_mgmt_frame(&rtw89_mlme, payload, pkt_size, rssi);
            }
            else if (ftype == 2U /* Data */ && pkt_size >= 32U &&
                     rtw89_mlme.state == MLME_WPA_HANDSHAKE)
            {
                uint32_t llc_off = (fc0 & 0x80U) ? 26U : 24U; /* QoS Data = +2B */
                if (pkt_size >= llc_off + 8U &&
                    payload[llc_off] == 0xAAU &&
                    payload[llc_off + 1] == 0xAAU &&
                    payload[llc_off + 6] == 0x88U &&
                    payload[llc_off + 7] == 0x8EU)
                {
                    int wpa_rc = wpa_process_eapol_key(&rtw89_mlme.wpa,
                                                       payload + llc_off + 8U,
                                                       pkt_size - (llc_off + 8U),
                                                       rtw89_tx_eapol);
                    if (wpa_rc == GOROS_OK && rtw89_mlme.wpa.state == WPA_STATE_COMPLETED)
                    {
                        rtw89_mlme.state = MLME_CONNECTED;
                        rtw89_drv.state = WIFI_STATE_CONNECTED;
                        strncpy(rtw89_drv.connected_ssid, rtw89_mlme.target_ssid, WIFI_SSID_MAX);
                        rtw89_drv.connected_ssid[WIFI_SSID_MAX] = '\0';
                        strncpy(rtw89_drv.status_text,
                                rtw89_mlme.wpa.is_wpa3 ? "Connected (WPA3-SAE)" : "Connected (WPA2-PSK)",
                                sizeof(rtw89_drv.status_text) - 1);
                    }
                    else if (wpa_rc < 0)
                    {
                        rtw89_mlme.state = MLME_FAILED;
                        rtw89_drv.state = WIFI_STATE_ERROR;
                        strncpy(rtw89_drv.status_text,
                                rtw89_mlme.wpa.is_wpa3 ? "WPA3 handshake failed" : "WPA2 handshake failed",
                                sizeof(rtw89_drv.status_text) - 1);
                    }
                }
            }
        }
    }
}

/* ==================== wifi_driver_t Geri Cagrilari ==================== */

static int rtw89_scan(void)
{
    if (!rtw89_st.present)
        return GOROS_ERR_IO;

    /* Firmware yukluyse H2C scan offload gonder, degilse dogrudan MLME aktif tarama yap */
    if (rtw89_st.fw_loaded)
        (void)rtw89_fw_h2c_scan_offload();

    int rc = wifi_mlme_start_scan(&rtw89_mlme);
    if (rc == GOROS_OK)
    {
        rtw89_drv.state = WIFI_STATE_SCANNING;
        strncpy(rtw89_drv.status_text,
                rtw89_st.fw_loaded ? "Scanning ch 1-13..." : "Scanning ch 1-13 (no FW)",
                sizeof(rtw89_drv.status_text) - 1);
    }
    return rc;
}

static int rtw89_connect(const char* ssid, const char* passphrase)
{
    if (!rtw89_st.present || ssid == NULL || ssid[0] == '\0')
        return GOROS_ERR_IO;

    int rc = wifi_mlme_start_connect(&rtw89_mlme, ssid, passphrase);
    if (rc == GOROS_OK)
    {
        rtw89_drv.state = WIFI_STATE_CONNECTING;
        strncpy(rtw89_drv.status_text,
                (rtw89_mlme.state == MLME_SAE_COMMIT_SENT) ? "WPA3-SAE Commit..." : "802.11 Auth/Assoc...",
                sizeof(rtw89_drv.status_text) - 1);
    }
    else
    {
        strncpy(rtw89_drv.status_text, "AP not found or invalid key",
                sizeof(rtw89_drv.status_text) - 1);
    }
    return rc;
}

static void rtw89_disconnect(void)
{
    wpa_ctx_reset(&rtw89_mlme.wpa);
    wifi_sae_reset(&rtw89_mlme.sae);
    rtw89_mlme.state = MLME_IDLE;
    rtw89_drv.connected_ssid[0] = '\0';
    if (rtw89_st.present)
    {
        rtw89_drv.state = WIFI_STATE_READY;
        strncpy(rtw89_drv.status_text,
                rtw89_st.fw_loaded ? "Ready" : "Ready (No FW - direct reg)",
                sizeof(rtw89_drv.status_text) - 1);
    }
}

static void rtw89_poll(void)
{
    if (!rtw89_st.present || !rtw89_st.dma_ready || rtw89_polling)
        return;

    rtw89_polling = 1;

    /* RPQ (C2H) halkasi kontrolu */
    uint16_t hw_rpq = rtw89_read16(R_AX_RPQ_RXBD_IDX);
    int budget = RTW89_POLL_BUDGET;
    while (budget-- > 0 && rtw89_st.rpq_idx != hw_rpq)
    {
        uint32_t idx = rtw89_st.rpq_idx;
        rtw89_handle_rx_frame(rxbuf_rpq[idx], RTW89_RPQ_BUF_SIZE);
        rxbd_rpq[idx].dword0 = RTW89_RPQ_BUF_SIZE;
        __asm__ volatile("" ::: "memory");
        rtw89_st.rpq_idx = (idx + 1U) % RTW89_RXBD_NUM_RPQ;
    }

    /* RXQ (802.11) halkasi kontrolu */
    uint16_t hw_rxq = rtw89_read16(R_AX_RXQ_RXBD_IDX);
    budget = RTW89_POLL_BUDGET;
    while (budget-- > 0 && rtw89_st.rxq_idx != hw_rxq)
    {
        uint32_t idx = rtw89_st.rxq_idx;
        rtw89_handle_rx_frame(rxbuf_rxq[idx], RTW89_RX_BUF_SIZE);
        rxbd_rxq[idx].dword0 = RTW89_RX_BUF_SIZE;
        __asm__ volatile("" ::: "memory");
        rtw89_st.rxq_idx = (idx + 1U) % RTW89_RXBD_NUM_RXQ;
    }

    /* MLME kanal tarama zamanlayicisini ve durum gecislerini ilerlet */
    wifi_mlme_tick(&rtw89_mlme);
    if (rtw89_drv.state == WIFI_STATE_SCANNING && rtw89_mlme.state == MLME_IDLE)
    {
        rtw89_drv.state = WIFI_STATE_READY;
        strncpy(rtw89_drv.status_text, "Scan complete", sizeof(rtw89_drv.status_text) - 1);
    }
    else if (rtw89_drv.state == WIFI_STATE_CONNECTING &&
             rtw89_mlme.state == MLME_CONNECTED &&
             rtw89_mlme.security == WIFI_SEC_OPEN)
    {
        rtw89_drv.state = WIFI_STATE_CONNECTED;
        strncpy(rtw89_drv.connected_ssid, rtw89_mlme.target_ssid, WIFI_SSID_MAX);
        rtw89_drv.connected_ssid[WIFI_SSID_MAX] = '\0';
        strncpy(rtw89_drv.status_text, "Connected (Open)", sizeof(rtw89_drv.status_text) - 1);
    }

    rtw89_polling = 0;
}

/* ==================== Surucu Baslatma ==================== */

int wifi_rtw89_initialize(void)
{
    memset(&rtw89_st, 0, sizeof(rtw89_st));
    memset(&rtw89_drv, 0, sizeof(rtw89_drv));

    pci_device_t dev;
    if (pci_find_device(RTW89_VENDOR_ID, RTW89_DEV_8852BE, &dev) == 0)
        return GOROS_ERR_NOT_FOUND;

    uint64_t bar = pci_get_bar64(&dev, 2) & ~0xFULL;
    if (bar == 0)
        bar = pci_get_bar64(&dev, 0) & ~0xFULL;
    if (bar == 0 || bar >= 0x100000000ULL)
        return GOROS_ERR_IO;

    rtw89_st.mmio_base = bar;
    pci_enable_memory_space(&dev);
    pci_enable_bus_master(&dev);

    /* Tum 64 KiB AX MAC kayit alanini cache-disable olarak esle */
    for (uint64_t off = 0; off < RTW89_MMIO_MAP_SIZE; off += PAGE_SIZE)
    {
        if (!vmm_is_mapped(rtw89_st.mmio_base + off))
            vmm_map_page(rtw89_st.mmio_base + off, rtw89_st.mmio_base + off,
                         VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE);
    }

    rtw89_st.chip_cfg1 = rtw89_read32(R_AX_SYS_CFG1);
    rtw89_st.chip_cfg2 = rtw89_read32(R_AX_SYS_CFG2);
    rtw89_st.present = 1;

    /* AX MAC guc acma, BB/RF baslangic tablolari ve PCIe DMA halkalari */
    (void)rtw89_mac_power_on();
    rtw89_apply_rf_bb_tables();
    rtw89_pci_setup_dma();

    /* VFS uzerinden rtw8852b_fw.bin yuklemeyi dene */
    int fw_rc = rtw89_load_firmware_vfs();

    rtw89_drv.name = "Realtek RTL8852BE";
    rtw89_drv.vendor_id = RTW89_VENDOR_ID;
    rtw89_drv.device_id = RTW89_DEV_8852BE;
    rtw89_drv.firmware_name = "rtw8852b_fw.bin";
    rtw89_drv.scan = rtw89_scan;
    rtw89_drv.connect = rtw89_connect;
    rtw89_drv.disconnect = rtw89_disconnect;
    rtw89_drv.poll = rtw89_poll;

    /* 802.11 MLME durum makinesini baslat */
    wifi_mlme_init(&rtw89_mlme, rtw89_drv.mac, rtw89_tx_mgmt, rtw89_fw_h2c_set_channel);

    if (fw_rc == GOROS_OK)
    {
        rtw89_drv.state = WIFI_STATE_READY;
        snprintf(rtw89_drv.status_text, sizeof(rtw89_drv.status_text),
                 "Ready (FW v%u)", rtw89_st.fw_ver);
    }
    else if (fw_rc == GOROS_ERR_NOT_FOUND)
    {
        rtw89_drv.state = WIFI_STATE_READY;
        strncpy(rtw89_drv.status_text, "Ready (No FW - direct reg)",
                sizeof(rtw89_drv.status_text) - 1);
        log_warn("RTW89: rtw8852b_fw.bin bulunamadi, surucu dogrudan AX MAC/BB/RF kayit modunda acildi (gercek donanimda FW offload icin /firmware/rtw8852b_fw.bin gerekir).");
    }
    else
    {
        rtw89_drv.state = WIFI_STATE_READY;
        snprintf(rtw89_drv.status_text, sizeof(rtw89_drv.status_text),
                 "Ready (FW err %d, direct reg)", fw_rc);
        log_warn("RTW89: Firmware yukleme hatasi (%d), dogrudan kayit modunda devam ediliyor.", fw_rc);
    }

    (void)rtw89_read8(R_AX_SYS_FUNC_EN);
    wifi_register_driver(&rtw89_drv);
    return GOROS_OK;
}
