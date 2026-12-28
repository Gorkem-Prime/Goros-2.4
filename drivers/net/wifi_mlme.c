#include "kernel.h"
#include "wifi_mlme.h"

/* GOROS 2.4 - IEEE 802.11 MLME (Kanal Tarama, AP Eslesme, Auth & Assoc) */

static const uint8_t mlme_scan_channels[WIFI_SCAN_CH_COUNT] =
{
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13
};

static const uint8_t bcast_mac[NET_MAC_LEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static void mlme_fill_hdr(wifi_mlme_t* mlme, wifi_frame_hdr_t* hdr,
                          uint8_t stype, const uint8_t dst[NET_MAC_LEN],
                          const uint8_t bssid[NET_MAC_LEN])
{
    hdr->frame_ctrl = (uint16_t)(((WIFI_FTYPE_MGMT & 0x03U) << 2) | ((stype & 0x0FU) << 4));
    hdr->duration = 0x013AU;
    memcpy(hdr->addr1, dst, NET_MAC_LEN);
    memcpy(hdr->addr2, mlme->own_mac, NET_MAC_LEN);
    memcpy(hdr->addr3, bssid, NET_MAC_LEN);
    hdr->seq_ctrl = (uint16_t)((mlme->seq_num++ & 0x0FFFU) << 4);
}

static int mlme_send_probe_req(wifi_mlme_t* mlme)
{
    if (mlme->tx_mgmt == NULL)
        return GOROS_ERR_UNSUPPORTED;

    uint8_t frame[sizeof(wifi_frame_hdr_t) + 12U];
    mlme_fill_hdr(mlme, (wifi_frame_hdr_t*)frame, WIFI_STYPE_PROBE_REQ, bcast_mac, bcast_mac);

    uint32_t off = (uint32_t)sizeof(wifi_frame_hdr_t);
    /* Wildcard SSID IE */
    frame[off++] = WIFI_IE_SSID;
    frame[off++] = 0U;
    /* Supported rates IE (1, 2, 5.5, 11, 6, 12, 24, 54 Mbps) */
    frame[off++] = WIFI_IE_RATES;
    frame[off++] = 8U;
    frame[off++] = 0x82U; frame[off++] = 0x84U; frame[off++] = 0x8BU; frame[off++] = 0x96U;
    frame[off++] = 0x0CU; frame[off++] = 0x18U; frame[off++] = 0x30U; frame[off++] = 0x6CU;

    return mlme->tx_mgmt(frame, off);
}

static int mlme_send_auth_req(wifi_mlme_t* mlme)
{
    if (mlme->tx_mgmt == NULL)
        return GOROS_ERR_UNSUPPORTED;

    uint8_t frame[sizeof(wifi_frame_hdr_t) + 6U];
    mlme_fill_hdr(mlme, (wifi_frame_hdr_t*)frame, WIFI_STYPE_AUTH,
                  mlme->target_bssid, mlme->target_bssid);

    uint32_t off = (uint32_t)sizeof(wifi_frame_hdr_t);
    /* Auth Algorithm = Open System (0) */
    frame[off++] = (uint8_t)(WIFI_AUTH_ALG_OPEN & 0xFFU);
    frame[off++] = 0x00U;
    /* Transaction Sequence = 1 */
    frame[off++] = (uint8_t)(WIFI_AUTH_SEQ_REQ & 0xFFU);
    frame[off++] = 0x00U;
    /* Status Code = 0 */
    frame[off++] = 0x00U;
    frame[off++] = 0x00U;

    return mlme->tx_mgmt(frame, off);
}

static int mlme_send_assoc_req(wifi_mlme_t* mlme)
{
    if (mlme->tx_mgmt == NULL)
        return GOROS_ERR_UNSUPPORTED;

    uint8_t frame[sizeof(wifi_frame_hdr_t) + 4U + 2U + WIFI_SSID_MAX + 10U + 22U];
    memset(frame, 0, sizeof(frame));
    mlme_fill_hdr(mlme, (wifi_frame_hdr_t*)frame, WIFI_STYPE_ASSOC_REQ,
                  mlme->target_bssid, mlme->target_bssid);

    uint32_t off = (uint32_t)sizeof(wifi_frame_hdr_t);
    uint16_t cap = 0x0401U; /* ESS + Short Slot Time */
    if (mlme->security != WIFI_SEC_OPEN)
        cap |= (1U << 4);   /* Privacy */
    frame[off++] = (uint8_t)(cap & 0xFFU);
    frame[off++] = (uint8_t)(cap >> 8);
    /* Listen interval = 10 */
    frame[off++] = 0x0AU;
    frame[off++] = 0x00U;

    /* SSID IE */
    size_t slen = strlen(mlme->target_ssid);
    if (slen > WIFI_SSID_MAX) slen = WIFI_SSID_MAX;
    frame[off++] = WIFI_IE_SSID;
    frame[off++] = (uint8_t)slen;
    memcpy(frame + off, mlme->target_ssid, slen);
    off += (uint32_t)slen;

    /* Supported Rates IE */
    frame[off++] = WIFI_IE_RATES;
    frame[off++] = 8U;
    frame[off++] = 0x82U; frame[off++] = 0x84U; frame[off++] = 0x8BU; frame[off++] = 0x96U;
    frame[off++] = 0x0CU; frame[off++] = 0x18U; frame[off++] = 0x30U; frame[off++] = 0x6CU;

    /* RSN (WPA2) IE */
    if (mlme->security == WIFI_SEC_WPA2 || mlme->security == WIFI_SEC_WPA3)
    {
        static const uint8_t rsn_ie[22] = {
            0x30, 0x14, 0x01, 0x00,
            0x00, 0x0F, 0xAC, 0x04,
            0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04,
            0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02,
            0x00, 0x00
        };
        memcpy(frame + off, rsn_ie, sizeof(rsn_ie));
        off += (uint32_t)sizeof(rsn_ie);
    }

    return mlme->tx_mgmt(frame, off);
}

void wifi_mlme_init(wifi_mlme_t* mlme, const uint8_t mac[NET_MAC_LEN],
                    wifi_mgmt_tx_fn tx_mgmt, wifi_set_ch_fn set_ch)
{
    if (mlme == NULL) return;
    memset(mlme, 0, sizeof(*mlme));
    if (mac != NULL)
        memcpy(mlme->own_mac, mac, NET_MAC_LEN);
    mlme->tx_mgmt = tx_mgmt;
    mlme->set_channel = set_ch;
    mlme->state = MLME_IDLE;
    wpa_ctx_reset(&mlme->wpa);
    wifi_sae_reset(&mlme->sae);
}

int wifi_mlme_match_ap(const char* ssid, wifi_ap_t* out_ap)
{
    if (ssid == NULL || ssid[0] == '\0')
        return GOROS_ERR_INVALID;

    uint32_t count = wifi_get_ap_count();
    for (uint32_t i = 0; i < count; i++)
    {
        const wifi_ap_t* ap = wifi_get_ap(i);
        if (ap != NULL && strcmp(ap->ssid, ssid) == 0)
        {
            if (out_ap != NULL) *out_ap = *ap;
            return GOROS_OK;
        }
    }
    return GOROS_ERR_NOT_FOUND;
}

int wifi_mlme_start_scan(wifi_mlme_t* mlme)
{
    if (mlme == NULL) return GOROS_ERR_INVALID;
    mlme->state = MLME_SCANNING;
    mlme->scan_ch_idx = 0;
    mlme->current_channel = mlme_scan_channels[0];
    mlme->last_ch_tick = scheduler_get_ticks();

    if (mlme->set_channel != NULL)
        (void)mlme->set_channel(mlme->current_channel, 0);
    (void)mlme_send_probe_req(mlme);
    return GOROS_OK;
}

void wifi_mlme_tick(wifi_mlme_t* mlme)
{
    if (mlme == NULL || mlme->state != MLME_SCANNING)
        return;

    uint64_t now = scheduler_get_ticks();
    if (now - mlme->last_ch_tick < 120ULL)
        return;

    mlme->last_ch_tick = now;
    mlme->scan_ch_idx++;
    if (mlme->scan_ch_idx >= WIFI_SCAN_CH_COUNT)
    {
        mlme->state = MLME_IDLE;
        return;
    }

    mlme->current_channel = mlme_scan_channels[mlme->scan_ch_idx];
    if (mlme->set_channel != NULL)
        (void)mlme->set_channel(mlme->current_channel, 0);
    (void)mlme_send_probe_req(mlme);
}

int wifi_mlme_start_connect(wifi_mlme_t* mlme, const char* ssid, const char* passphrase)
{
    if (mlme == NULL || ssid == NULL || ssid[0] == '\0')
        return GOROS_ERR_INVALID;

    wifi_ap_t ap;
    if (wifi_mlme_match_ap(ssid, &ap) != GOROS_OK)
        return GOROS_ERR_NOT_FOUND;

    memcpy(mlme->target_bssid, ap.bssid, NET_MAC_LEN);
    strncpy(mlme->target_ssid, ap.ssid, WIFI_SSID_MAX);
    mlme->target_ssid[WIFI_SSID_MAX] = '\0';
    mlme->security = ap.security;
    mlme->current_channel = ap.channel ? ap.channel : 1U;

    if (ap.security == WIFI_SEC_WPA3)
    {
        int rc = wifi_sae_init(&mlme->sae, passphrase, mlme->own_mac, ap.bssid);
        if (rc != GOROS_OK)
        {
            mlme->state = MLME_FAILED;
            return rc;
        }
        if (mlme->set_channel != NULL)
            (void)mlme->set_channel(mlme->current_channel, ap.channel > 14U ? 1U : 0U);

        uint8_t frame[sizeof(wifi_frame_hdr_t) + 128U];
        mlme_fill_hdr(mlme, (wifi_frame_hdr_t*)frame, WIFI_STYPE_AUTH,
                      mlme->target_bssid, mlme->target_bssid);
        uint32_t body_len = 0;
        rc = wifi_sae_build_commit(&mlme->sae, frame + sizeof(wifi_frame_hdr_t), 128U, &body_len);
        if (rc != GOROS_OK)
        {
            mlme->state = MLME_FAILED;
            return rc;
        }
        mlme->state = MLME_SAE_COMMIT_SENT;
        return (mlme->tx_mgmt != NULL) ? mlme->tx_mgmt(frame, (uint32_t)sizeof(wifi_frame_hdr_t) + body_len) : GOROS_ERR_UNSUPPORTED;
    }
    else if (ap.security == WIFI_SEC_WPA2)
    {
        int rc = wpa_ctx_init_psk(&mlme->wpa, ap.ssid, passphrase,
                                  ap.bssid, mlme->own_mac, 0);
        if (rc != GOROS_OK)
        {
            mlme->state = MLME_FAILED;
            return rc;
        }
    }

    if (mlme->set_channel != NULL)
        (void)mlme->set_channel(mlme->current_channel, ap.channel > 14U ? 1U : 0U);

    mlme->state = MLME_AUTH_SENT;
    return mlme_send_auth_req(mlme);
}

void wifi_mlme_on_mgmt_frame(wifi_mlme_t* mlme, const uint8_t* frame, uint32_t len, int8_t rssi)
{
    if (mlme == NULL || frame == NULL || len < sizeof(wifi_frame_hdr_t))
        return;

    const wifi_frame_hdr_t* hdr = (const wifi_frame_hdr_t*)frame;
    uint8_t ftype = (uint8_t)((hdr->frame_ctrl >> 2) & 0x03U);
    uint8_t stype = (uint8_t)((hdr->frame_ctrl >> 4) & 0x0FU);
    if (ftype != WIFI_FTYPE_MGMT)
        return;

    if (stype == WIFI_STYPE_BEACON || stype == WIFI_STYPE_PROBE_RESP)
    {
        wifi_parse_beacon(frame, len, rssi);
        return;
    }

    const uint8_t* body = frame + sizeof(wifi_frame_hdr_t);
    uint32_t body_len = len - (uint32_t)sizeof(wifi_frame_hdr_t);

    if (stype == WIFI_STYPE_AUTH && body_len >= 6U)
    {
        uint16_t alg    = (uint16_t)body[0] | ((uint16_t)body[1] << 8);
        uint16_t seq    = (uint16_t)body[2] | ((uint16_t)body[3] << 8);
        uint16_t status = (uint16_t)body[4] | ((uint16_t)body[5] << 8);

        if (mlme->state == MLME_AUTH_SENT && alg == WIFI_AUTH_ALG_OPEN)
        {
            if (status == WIFI_STATUS_SUCCESS)
            {
                mlme->state = MLME_ASSOC_SENT;
                (void)mlme_send_assoc_req(mlme);
            }
            else
            {
                mlme->state = MLME_FAILED;
            }
        }
        else if (mlme->state == MLME_SAE_COMMIT_SENT && alg == WIFI_AUTH_ALG_SAE && seq == 1U)
        {
            if (status != WIFI_STATUS_SUCCESS)
            {
                mlme->state = MLME_FAILED;
                return;
            }
            uint8_t confirm_frame[sizeof(wifi_frame_hdr_t) + 64U];
            mlme_fill_hdr(mlme, (wifi_frame_hdr_t*)confirm_frame, WIFI_STYPE_AUTH,
                          mlme->target_bssid, mlme->target_bssid);
            uint32_t c_len = 0;
            int rc = wifi_sae_process_commit(&mlme->sae, body, body_len,
                                             confirm_frame + sizeof(wifi_frame_hdr_t), 64U, &c_len);
            if (rc == GOROS_OK)
            {
                mlme->state = MLME_SAE_CONFIRM_SENT;
                if (mlme->tx_mgmt != NULL)
                    (void)mlme->tx_mgmt(confirm_frame, (uint32_t)sizeof(wifi_frame_hdr_t) + c_len);
            }
            else
            {
                mlme->state = MLME_FAILED;
            }
        }
        else if (mlme->state == MLME_SAE_CONFIRM_SENT && alg == WIFI_AUTH_ALG_SAE && seq == 2U)
        {
            if (status == WIFI_STATUS_SUCCESS &&
                wifi_sae_process_confirm(&mlme->sae, body, body_len) == GOROS_OK)
            {
                (void)wpa_ctx_init_pmk(&mlme->wpa, mlme->sae.pmk,
                                       mlme->target_bssid, mlme->own_mac, 1);
                mlme->state = MLME_ASSOC_SENT;
                (void)mlme_send_assoc_req(mlme);
            }
            else
            {
                mlme->state = MLME_FAILED;
            }
        }
    }
    else if (stype == WIFI_STYPE_ASSOC_RESP && mlme->state == MLME_ASSOC_SENT && body_len >= 6U)
    {
        uint16_t status = (uint16_t)body[2] | ((uint16_t)body[3] << 8);
        if (status == WIFI_STATUS_SUCCESS)
        {
            mlme->aid = (uint16_t)body[4] | ((uint16_t)(body[5] & 0x3FU) << 8);
            if (mlme->security == WIFI_SEC_WPA2 || mlme->security == WIFI_SEC_WPA3)
                mlme->state = MLME_WPA_HANDSHAKE;
            else
                mlme->state = MLME_CONNECTED;
        }
        else
        {
            mlme->state = MLME_FAILED;
        }
    }
}
