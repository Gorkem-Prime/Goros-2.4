#ifndef GOROS_WIFI_MLME_H
#define GOROS_WIFI_MLME_H

#include "types.h"
#include "wifi.h"
#include "wifi_wpa.h"
#include "wifi_sae.h"

/* GOROS 2.4 - IEEE 802.11 MLME (Tarama, Kanal Degisimi, Auth/Assoc, WPA3-SAE) */

#define WIFI_STYPE_ASSOC_REQ    0x00U
#define WIFI_STYPE_ASSOC_RESP   0x01U

#define WIFI_AUTH_ALG_OPEN      0U
#define WIFI_AUTH_SEQ_REQ       1U
#define WIFI_AUTH_SEQ_RESP      2U
#define WIFI_STATUS_SUCCESS     0U

#define WIFI_SCAN_CH_COUNT      13U

typedef enum
{
    MLME_IDLE = 0,
    MLME_SCANNING,
    MLME_AUTH_SENT,
    MLME_SAE_COMMIT_SENT,
    MLME_SAE_CONFIRM_SENT,
    MLME_ASSOC_SENT,
    MLME_WPA_HANDSHAKE,
    MLME_CONNECTED,
    MLME_FAILED
} wifi_mlme_state_t;

typedef int (*wifi_mgmt_tx_fn)(const uint8_t* frame, uint32_t len);
typedef int (*wifi_set_ch_fn)(uint8_t channel, uint8_t band_5g);

typedef struct
{
    wifi_mlme_state_t state;
    uint8_t           own_mac[NET_MAC_LEN];
    uint8_t           target_bssid[NET_MAC_LEN];
    char              target_ssid[WIFI_SSID_MAX + 1U];
    uint8_t           current_channel;
    uint8_t           scan_ch_idx;
    uint64_t          last_ch_tick;
    uint16_t          seq_num;
    uint16_t          aid;
    wifi_security_t   security;
    wpa_ctx_t         wpa;
    wifi_sae_ctx_t    sae;
    wifi_mgmt_tx_fn   tx_mgmt;
    wifi_set_ch_fn    set_channel;
} wifi_mlme_t;

void wifi_mlme_init(wifi_mlme_t* mlme, const uint8_t mac[NET_MAC_LEN],
                    wifi_mgmt_tx_fn tx_mgmt, wifi_set_ch_fn set_ch);
int  wifi_mlme_match_ap(const char* ssid, wifi_ap_t* out_ap);
int  wifi_mlme_start_scan(wifi_mlme_t* mlme);
void wifi_mlme_tick(wifi_mlme_t* mlme);
int  wifi_mlme_start_connect(wifi_mlme_t* mlme, const char* ssid, const char* passphrase);
void wifi_mlme_on_mgmt_frame(wifi_mlme_t* mlme, const uint8_t* frame, uint32_t len, int8_t rssi);

#endif /* GOROS_WIFI_MLME_H */
